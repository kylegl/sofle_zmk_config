#include "usb_command_protocol.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static bool number(const char **cursor, int minimum, int maximum, int *value) {
    const char *start = *cursor;
    if (*start == '-') {
        start++;
    }
    if (*start < '0' || *start > '9') {
        return false;
    }
    errno = 0;
    char *end;
    long parsed = strtol(*cursor, &end, 10);
    if (errno || parsed < minimum || parsed > maximum) {
        return false;
    }
    *cursor = end;
    *value = (int)parsed;
    return true;
}

#define USB_COMMAND_ALLOWED_MODS 0x77 /* LCTRL|LSHIFT|LALT|RCTRL|RSHIFT|RALT (no GUI keys) */
#define USB_COMMAND_ALT_MASK 0x44     /* LALT|RALT */

/* Standalone modifier usages allowed for TAP / KEY_DOWN: LCTRL(224), LSHIFT(225), RCTRL(228), RSHIFT(229).
 * GUI (227, 231) and standalone ALT (226, 230) remain blocked to prevent OS shortcuts. */
static bool is_allowed_standalone_modifier(int usage) {
    return usage == 224 || usage == 225 || usage == 228 || usage == 229;
}

static bool is_allowed_single_key(int usage) {
    return (usage >= 4 && usage <= 115) || is_allowed_standalone_modifier(usage);
}

struct usb_command_result usb_command_parse(struct usb_command_session *session,
                                            const char *line, int64_t now) {
    struct usb_command_result result = {.reply = "ERR COMMAND"};
    if (strcmp(line, "PING") == 0) {
        result.reply = "PONG SOFLE_USB_V4";
        return result;
    }
    if (strcmp(line, "ARM") == 0) {
        session->armed_until = now + USB_COMMAND_LEASE_MS;
        result.reply = "OK ARM";
        return result;
    }
    if (strcmp(line, "DISARM") == 0 || strcmp(line, "RELEASE_ALL") == 0) {
        session->armed_until = 0;
        result.kind = USB_COMMAND_RELEASE;
        result.reply = strcmp(line, "DISARM") == 0 ? "OK DISARM" : "OK RELEASE_ALL";
        return result;
    }
    if (strcmp(line, "KEY_UP") == 0) {
        result.kind = USB_COMMAND_KEY_UP;
        result.reply = "OK KEY_UP";
        return result;
    }

    const char *args;
    if (strncmp(line, "TAP ", 4) == 0) {
        args = line + 4;
        if (!number(&args, 4, 231, &result.first) || !is_allowed_single_key(result.first)) {
            goto invalid;
        }
        result.kind = USB_COMMAND_TAP;
        result.reply = "OK TAP";
    } else if (strncmp(line, "CHORD ", 6) == 0) {
        args = line + 6;
        if (!number(&args, 1, 127, &result.first) || *args++ != ' ' ||
            !number(&args, 4, 115, &result.second) || *args++ != ' ' ||
            !number(&args, 1, 1000, &result.hold_ms)) {
            goto invalid;
        }
        if ((result.first & ~USB_COMMAND_ALLOWED_MODS) != 0) {
            goto invalid;
        }
        if ((result.first & USB_COMMAND_ALT_MASK) != 0 &&
            (result.second == 43 /* TAB */ || result.second == 61 /* F4 */)) {
            goto invalid;
        }
        if (*args) {
            if (*args++ != ' ' || !number(&args, 0, 100, &result.pre_ms)) {
                goto invalid;
            }
            if (*args && (*args++ != ' ' || !number(&args, 0, 100, &result.post_ms) || *args)) {
                goto invalid;
            }
        }
        result.kind = USB_COMMAND_CHORD;
        result.reply = "OK CHORD";
    } else if (strncmp(line, "KEY_DOWN ", 9) == 0) {
        args = line + 9;
        if (!number(&args, 4, 231, &result.first) || *args || !is_allowed_single_key(result.first)) {
            goto invalid;
        }
        if (result.first == 65 /* F8 */ || result.first == 69 /* F12 */) {
            goto invalid;
        }
        result.kind = USB_COMMAND_KEY_DOWN;
        result.reply = "OK KEY_DOWN";
    } else if (strncmp(line, "MOVE ", 5) == 0) {
        args = line + 5;
        if (!number(&args, -127, 127, &result.first) || *args++ != ' ' ||
            !number(&args, -127, 127, &result.second) || *args) {
            goto invalid;
        }
        result.kind = USB_COMMAND_MOVE;
        result.reply = "OK MOVE";
    } else if (strncmp(line, "CLICK ", 6) == 0) {
        args = line + 6;
        if (!number(&args, 1, 5, &result.first)) {
            goto invalid;
        }
        result.kind = USB_COMMAND_CLICK;
        result.reply = "OK CLICK";
    } else if (strncmp(line, "SCROLL ", 7) == 0) {
        args = line + 7;
        if (!number(&args, -127, 127, &result.first) || *args) {
            goto invalid;
        }
        result.kind = USB_COMMAND_SCROLL;
        result.reply = "OK SCROLL";
    } else {
        goto invalid;
    }

    if (result.kind == USB_COMMAND_TAP || result.kind == USB_COMMAND_CLICK) {
        result.hold_ms = 15;
        if (*args && (*args++ != ' ' || !number(&args, 1, 1000, &result.hold_ms) || *args)) {
            goto invalid;
        }
    }
    int total_ms = result.pre_ms + result.hold_ms + result.post_ms;
    if (session->armed_until <= now || session->armed_until - now < total_ms) {
        session->armed_until = 0;
        result.kind = USB_COMMAND_NONE;
        result.reply = "ERR DISARMED";
    }
    return result;

invalid:
    session->armed_until = 0;
    result.kind = USB_COMMAND_NONE;
    result.reply = "ERR COMMAND";
    return result;
}

int usb_command_feed(struct usb_command_reader *reader, unsigned char byte) {
    if (byte == '\n') {
        if (reader->length && reader->line[reader->length - 1] == '\r') {
            reader->length--;
        }
        reader->line[reader->length] = '\0';
        int result = reader->invalid ? -1 : 1;
        reader->length = 0;
        reader->invalid = false;
        return result;
    }
    if (reader->invalid) {
        return 0;
    }
    if (reader->length >= USB_COMMAND_LINE_SIZE - 1 ||
        (byte != '\r' && (byte < ' ' || byte > '~')) ||
        (reader->length && reader->line[reader->length - 1] == '\r')) {
        reader->invalid = true;
        return 0;
    }
    reader->line[reader->length++] = (char)byte;
    return 0;
}
