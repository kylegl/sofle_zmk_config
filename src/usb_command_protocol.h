#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define USB_COMMAND_LINE_SIZE 96
#define USB_COMMAND_LEASE_MS 5000
#define USB_COMMAND_JOY_AXIS_COUNT 8
#define USB_COMMAND_JOY_AXIS_MIN (-32767)
#define USB_COMMAND_JOY_AXIS_MAX 32767
#define USB_COMMAND_JOY_BTN_MAX 128
#define USB_COMMAND_JOY_HAT_MAX 4
#define USB_COMMAND_JOY_HAT_CENTER 8

#define USB_COMMAND_STATUS_REPORT_ID 3
#define USB_COMMAND_STATUS_REPORT_SIZE 16
#define USB_COMMAND_STATUS_NAME_MAX 11

enum usb_hid_layer_op {
    USB_HID_LAYER_OP_NONE = 0,
    USB_HID_LAYER_OP_SET_BASE_INDEX = 1,
    USB_HID_LAYER_OP_SET_BASE_NAME = 2,
};

struct usb_hid_layer_cmd {
    enum usb_hid_layer_op op;
    uint8_t layer_index;
    char layer_name[USB_COMMAND_STATUS_NAME_MAX + 1];
};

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
    USB_COMMAND_JOY_AXES,
    USB_COMMAND_JOY_AXIS,
    USB_COMMAND_JOY_TAP,
    USB_COMMAND_JOY_BTN,
    USB_COMMAND_JOY_HAT,
    USB_COMMAND_JOY_HAT_TAP,
    USB_COMMAND_JOY_RESET,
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
    int16_t axes[USB_COMMAND_JOY_AXIS_COUNT];
    uint8_t axis_count;
    const char *reply;
};

/* The transport executes results synchronously. ARM expires, actions never renew it. */
struct usb_command_result usb_command_parse(struct usb_command_session *session,
                                            const char *line, int64_t now);

/* Returns 1 for a complete line, -1 for a rejected frame, 0 while accumulating. */
int usb_command_feed(struct usb_command_reader *reader, unsigned char byte);

/* Parses a 16-byte Vendor HID Feature SetReport for Report ID 3:
 * [3, 'K', 'C', op, layer_index, name[11]]. Returns true when valid. */
bool usb_hid_layer_cmd_parse(const uint8_t *buf, size_t len, struct usb_hid_layer_cmd *out);

/* ASCII case-insensitive equality for layer names. */
bool usb_hid_layer_name_eq(const char *a, const char *b);
