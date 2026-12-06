#pragma once

#include <stdbool.h>
#include <stdint.h>

#define USB_COMMAND_LINE_SIZE 64
#define USB_COMMAND_LEASE_MS 5000

enum usb_command_kind {
    USB_COMMAND_NONE,
    USB_COMMAND_RELEASE,
    USB_COMMAND_TAP,
    USB_COMMAND_CHORD,
    USB_COMMAND_KEY_DOWN,
    USB_COMMAND_KEY_UP,
    USB_COMMAND_MOVE,
    USB_COMMAND_CLICK,
    USB_COMMAND_SCROLL,
};

struct usb_command_session {
    int64_t armed_until;
};

struct usb_command_reader {
    char line[USB_COMMAND_LINE_SIZE];
    unsigned int length;
    bool invalid;
};

struct usb_command_result {
    enum usb_command_kind kind;
    int first;
    int second;
    int hold_ms;
    int pre_ms;
    int post_ms;
    const char *reply;
};

/* The transport executes results synchronously. ARM expires, actions never renew it. */
struct usb_command_result usb_command_parse(struct usb_command_session *session,
                                            const char *line, int64_t now);

/* Returns 1 for a complete line, -1 for a rejected frame, 0 while accumulating. */
int usb_command_feed(struct usb_command_reader *reader, unsigned char byte);
