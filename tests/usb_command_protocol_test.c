#include "usb_command_protocol.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct usb_command_session session;

static struct usb_command_result command(const char *line, int64_t now, const char *reply) {
    struct usb_command_result result = usb_command_parse(&session, line, now);
    assert(strcmp(result.reply, reply) == 0);
    return result;
}

int main(void) {
    command("PING", 0, "PONG SOFLE_USB_V4");
    assert(session.armed_until == 0);
    assert(command("TAP 4", 0, "ERR DISARMED").kind == USB_COMMAND_NONE);
    assert(command("KEY_DOWN 9", 0, "ERR DISARMED").kind == USB_COMMAND_NONE);
    assert(command("KEY_UP", 0, "OK KEY_UP").kind == USB_COMMAND_KEY_UP);
    command("ARM", 100, "OK ARM");
    assert(command("TAP 4", 101, "OK TAP").kind == USB_COMMAND_TAP);
    assert(command("TAP 224 110", 101, "OK TAP").first == 224);
    assert(command("TAP 225 110", 101, "OK TAP").first == 225);
    assert(command("TAP 228 110", 101, "OK TAP").first == 228);
    assert(command("TAP 229 110", 101, "OK TAP").first == 229);
    struct usb_command_result key_down = command("KEY_DOWN 9", 101, "OK KEY_DOWN");
    assert(key_down.kind == USB_COMMAND_KEY_DOWN && key_down.first == 9);
    assert(command("KEY_DOWN 224", 101, "OK KEY_DOWN").first == 224);
    assert(command("KEY_DOWN 225", 101, "OK KEY_DOWN").first == 225);
    assert(command("KEY_DOWN 228", 101, "OK KEY_DOWN").first == 228);
    assert(command("KEY_DOWN 229", 101, "OK KEY_DOWN").first == 229);
    assert(command("KEY_UP", 102, "OK KEY_UP").kind == USB_COMMAND_KEY_UP);
    struct usb_command_result chord = command("CHORD 3 21 108 22 19", 101, "OK CHORD");
    assert(chord.kind == USB_COMMAND_CHORD && chord.first == 3 && chord.second == 21 &&
           chord.hold_ms == 108 && chord.pre_ms == 22 && chord.post_ms == 19);
    struct usb_command_result chord_no_stagger = command("CHORD 18 6 95", 101, "OK CHORD");
    assert(chord_no_stagger.kind == USB_COMMAND_CHORD && chord_no_stagger.pre_ms == 0 && chord_no_stagger.post_ms == 0);
    struct usb_command_result move = command("MOVE -127 127", 5099, "OK MOVE");
    assert(move.first == -127 && move.second == 127);
    assert(command("CLICK 5", 5000, "OK CLICK").first == 5);
    assert(command("TAP 4 94", 5000, "OK TAP").hold_ms == 94);
    assert(command("TAP 4", 5000, "OK TAP").hold_ms == 15);
    assert(command("CLICK 1 1000", 4100, "OK CLICK").hold_ms == 1000);
    assert(command("CLICK 1 1000", 4101, "ERR DISARMED").kind == USB_COMMAND_NONE);
    command("ARM", 100, "OK ARM");
    assert(command("CHORD 3 21 500 50 50", 4500, "OK CHORD").kind == USB_COMMAND_CHORD);
    assert(command("CHORD 3 21 500 50 50", 4501, "ERR DISARMED").kind == USB_COMMAND_NONE);
    command("ARM", 100, "OK ARM");
    assert(command("SCROLL -127", 5099, "OK SCROLL").first == -127);
    /* Commands and PING must not extend the arm lease. */
    command("PING", 5099, "PONG SOFLE_USB_V4");
    assert(command("TAP 4", 5100, "ERR DISARMED").kind == USB_COMMAND_NONE);

    const char *invalid[] = {
        "TAP 3", "TAP 116", "TAP 223", "TAP 226", "TAP 227", "TAP 230", "TAP 231", "TAP 232",
        "TAP +4", "TAP 4x", "TAP 4 ", "TAP 4 0", "TAP ",
        "KEY_DOWN 3", "KEY_DOWN 116", "KEY_DOWN 223", "KEY_DOWN 226", "KEY_DOWN 227", "KEY_DOWN 230", "KEY_DOWN 231", "KEY_DOWN 232",
        "KEY_DOWN 65", "KEY_DOWN 69", "KEY_DOWN 9 100", "KEY_UP 9",
        "CHORD 0 4 100", "CHORD 8 4 100", "CHORD 128 4 100",
        "CHORD 4 61 100", "CHORD 64 43 100", "CHORD 3 21 1001",
        "CHORD 3 21 100 101 0", "CHORD 3 21 100 10 101", "CHORD 3 21",
        "CLICK 3 1001", "TAP 4 5 5", "TAP 4 -5",
        "TAP 999999999999999999999999999999999999", "MOVE 1", "MOVE 1 2 3",
        "MOVE -128 0", "MOVE 0 128", "MOVE  1 2", "MOVE 1  2", "CLICK 0",
        "CLICK 6", "SCROLL 128", "ARM x", "PING x", "", "RELEASE_ALL x",
    };
    for (unsigned int i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        command("ARM", 100, "OK ARM");
        assert(command(invalid[i], 101, "ERR COMMAND").kind == USB_COMMAND_NONE);
        assert(session.armed_until == 0);
    }
    command("ARM", 100, "OK ARM");
    assert(command("RELEASE_ALL", 101, "OK RELEASE_ALL").kind == USB_COMMAND_RELEASE);
    command("TAP 4", 102, "ERR DISARMED");
    command("ARM", 100, "OK ARM");
    command("DISARM", 101, "OK DISARM");
    command("CLICK 1", 102, "ERR DISARMED");

    struct usb_command_reader reader = {0};
    const char *frame = "PING\r\n";
    for (unsigned int i = 0; i < strlen(frame) - 1; i++) {
        assert(usb_command_feed(&reader, frame[i]) == 0);
    }
    assert(usb_command_feed(&reader, '\n') == 1);
    assert(strcmp(reader.line, "PING") == 0);
    /* Oversize and binary frames cannot execute a valid-looking suffix. */
    for (int i = 0; i < USB_COMMAND_LINE_SIZE + 10; i++) {
        usb_command_feed(&reader, 'A');
    }
    assert(usb_command_feed(&reader, '\n') == -1);
    usb_command_feed(&reader, 0);
    usb_command_feed(&reader, 'A');
    assert(usb_command_feed(&reader, '\n') == -1);
    usb_command_feed(&reader, '\r');
    usb_command_feed(&reader, 'A');
    assert(usb_command_feed(&reader, '\n') == -1);
    for (unsigned int i = 0; i < strlen("PING"); i++) {
        usb_command_feed(&reader, "PING"[i]);
    }
    assert(usb_command_feed(&reader, '\n') == 1);
    assert(strcmp(reader.line, "PING") == 0);
    puts("USB command parser, lease, bounds and framing tests passed");
    return 0;
}
