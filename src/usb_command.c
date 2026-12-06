#include <errno.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/usb/class/usb_hid.h>
#include <zmk/usb.h>

#include "usb_command_protocol.h"

/* HID_0 remains entirely owned by ZMK. HID_1 never edits physical-key state. */
static const uint8_t descriptor[] = {
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, 0x01,
    0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00,
    0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x01,
    0x19, 0x00, 0x29, 0x73, 0x15, 0x00, 0x25, 0x73,
    0x75, 0x08, 0x95, 0x06, 0x81, 0x00, 0xc0,
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x85, 0x02,
    0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01,
    0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01,
    0x95, 0x05, 0x81, 0x02, 0x75, 0x03, 0x95, 0x01,
    0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
    0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08,
    0x95, 0x03, 0x81, 0x06, 0xc0, 0xc0,
};

static const struct device *hid;
static const struct device *serial = DEVICE_DT_GET(DT_CHOSEN(sofle_usb_command_uart));
static K_SEM_DEFINE(hid_ready, 1, 1);
static uint8_t pending_release;
static uint8_t held_key;

static void in_ready(const struct device *dev) { k_sem_give(&hid_ready); }

static const struct hid_ops hid_ops = {.int_in_ready = in_ready};

static int init_hid(void) {
    hid = device_get_binding("HID_1");
    if (!hid || !device_is_ready(serial)) {
        hid = NULL;
        return -ENODEV;
    }
    usb_hid_register_device(hid, descriptor, sizeof(descriptor), &hid_ops);
    int err = usb_hid_init(hid);
    if (err) {
        hid = NULL;
    }
    return err;
}

SYS_INIT(init_hid, APPLICATION, CONFIG_ZMK_USB_HID_INIT_PRIORITY);

static int write_report(const uint8_t *bytes, size_t size) {
    static uint8_t transfer_buffer[9];
    if (!zmk_usb_is_hid_ready() || zmk_usb_get_status() == USB_DC_SUSPEND) {
        return -ENOTCONN;
    }
    int err = k_sem_take(&hid_ready, K_MSEC(40));
    if (err) {
        return err;
    }
    /* nRF USB DMA retains this pointer until int_in_ready, beyond this call's lifetime. */
    memcpy(transfer_buffer, bytes, size);
    err = hid_int_ep_write(hid, transfer_buffer, size, NULL);
    if (err) {
        k_sem_give(&hid_ready);
    }
    return err;
}

static int release_keyboard(void) {
    static const uint8_t keyboard[] = {1, 0, 0, 0, 0, 0, 0, 0, 0};
    held_key = 0;
    if (pending_release & 1) {
        int err = write_report(keyboard, sizeof(keyboard));
        if (err) {
            return err;
        }
        pending_release &= ~1;
    }
    return 0;
}

static int release_mouse(void) {
    static const uint8_t mouse[] = {2, 0, 0, 0, 0};
    if (pending_release & 2) {
        int err = write_report(mouse, sizeof(mouse));
        if (err) {
            return err;
        }
        pending_release &= ~2;
    }
    return 0;
}

static int release_inputs(void) {
    int err = release_keyboard();
    if (err) {
        return err;
    }
    return release_mouse();
}

static bool port_connected(void) {
    uint32_t dtr = 0;
    return !uart_line_ctrl_get(serial, UART_LINE_CTRL_DTR, &dtr) && dtr &&
           zmk_usb_is_hid_ready() && zmk_usb_get_status() != USB_DC_SUSPEND;
}

static int wait_guarded(int ms, int64_t lease_end) {
    if (ms <= 0) {
        return 0;
    }
    int64_t end = k_uptime_get() + ms;
    while (true) {
        int64_t now = k_uptime_get();
        if (!port_connected() || now >= lease_end) {
            return -ECANCELED;
        }
        if (now >= end) {
            return 0;
        }
        k_msleep(MIN(5, MIN(end, lease_end) - now));
    }
}

static void set_keyboard_usage(uint8_t keyboard[9], uint8_t usage) {
    if (usage >= 224 && usage <= 231) {
        keyboard[1] = BIT(usage - 224);
    } else {
        keyboard[3] = usage;
    }
}

static int execute(const struct usb_command_result *command, int64_t lease_end) {
    if (command->kind == USB_COMMAND_RELEASE) {
        held_key = 0;
        pending_release |= 3;
        return release_inputs();
    }
    if (command->kind == USB_COMMAND_KEY_UP) {
        held_key = 0;
        pending_release |= 1;
        return release_keyboard();
    }
    if (command->kind == USB_COMMAND_NONE) {
        return 0;
    }
    bool is_mouse = command->kind == USB_COMMAND_MOVE ||
                    command->kind == USB_COMMAND_CLICK ||
                    command->kind == USB_COMMAND_SCROLL;
    if (is_mouse) {
        if (pending_release & 2) {
            return -EBUSY;
        }
    } else if (pending_release) {
        return -EBUSY;
    }
    uint8_t keyboard[] = {1, 0, 0, 0, 0, 0, 0, 0, 0};
    uint8_t mouse[] = {2, 0, 0, 0, 0};
    int err;
    switch (command->kind) {
    case USB_COMMAND_KEY_DOWN:
        set_keyboard_usage(keyboard, (uint8_t)command->first);
        pending_release |= 1;
        err = write_report(keyboard, sizeof(keyboard));
        if (!err) {
            held_key = (uint8_t)command->first;
            return 0;
        }
        break;
    case USB_COMMAND_TAP:
        set_keyboard_usage(keyboard, (uint8_t)command->first);
        pending_release |= 1;
        err = write_report(keyboard, sizeof(keyboard));
        if (!err) {
            err = wait_guarded(command->hold_ms, lease_end);
        }
        break;
    case USB_COMMAND_CHORD:
        keyboard[1] = (uint8_t)command->first;
        pending_release |= 1;
        if (command->pre_ms > 0) {
            err = write_report(keyboard, sizeof(keyboard));
            if (!err) {
                err = wait_guarded(command->pre_ms, lease_end);
            }
        } else {
            err = 0;
        }
        if (!err) {
            keyboard[3] = (uint8_t)command->second;
            err = write_report(keyboard, sizeof(keyboard));
        }
        if (!err) {
            err = wait_guarded(command->hold_ms, lease_end);
        }
        if (!err && command->post_ms > 0) {
            keyboard[3] = 0;
            err = write_report(keyboard, sizeof(keyboard));
            if (!err) {
                err = wait_guarded(command->post_ms, lease_end);
            }
        }
        break;
    case USB_COMMAND_MOVE:
        mouse[2] = (uint8_t)command->first;
        mouse[3] = (uint8_t)command->second;
        err = write_report(mouse, sizeof(mouse));
        return err;
    case USB_COMMAND_CLICK:
        mouse[1] = BIT(command->first - 1);
        pending_release |= 2;
        err = write_report(mouse, sizeof(mouse));
        if (!err) {
            err = wait_guarded(command->hold_ms, lease_end);
        }
        {
            int release_err = release_mouse();
            return err ? err : release_err;
        }
    case USB_COMMAND_SCROLL:
        mouse[4] = (uint8_t)command->first;
        err = write_report(mouse, sizeof(mouse));
        return err;
    default:
        return 0;
    }
    /* Even ambiguous failures must be followed by neutral reports, never a retry of the action. */
    int release_err = release_inputs();
    return err ? err : release_err;
}

static void reply(const char *message) {
    /* This CDC node deliberately has no hw-flow-control, so poll_out cannot block. */
    for (const char *p = message; *p; p++) {
        uart_poll_out(serial, *p);
    }
    uart_poll_out(serial, '\n');
}

static void command_thread(void *a, void *b, void *c) {
    if (!hid) {
        return;
    }
    struct usb_command_session session = {0};
    struct usb_command_reader reader = {0};
    bool was_connected = false;
    for (;;) {
        bool connected = port_connected();
        if (connected != was_connected) {
            session.armed_until = 0;
            memset(&reader, 0, sizeof(reader));
            held_key = 0;
            pending_release |= 3;
            was_connected = connected;
        }
        enum usb_dc_status_code usb_status = zmk_usb_get_status();
        if (usb_status == USB_DC_RESET || usb_status == USB_DC_DISCONNECTED) {
            /* Bus reset cancels DMA. Serial DTR changes alone do not. */
            k_sem_give(&hid_ready);
        }
        if (session.armed_until && k_uptime_get() >= session.armed_until) {
            session.armed_until = 0;
            held_key = 0;
            pending_release |= 3;
        }
        /* Serial close or lease expiry disarms commands, and never stops HID release retries. */
        if (zmk_usb_is_hid_ready() && zmk_usb_get_status() != USB_DC_SUSPEND) {
            if (!held_key) {
                release_keyboard();
            }
            release_mouse();
        }
        /* Bound work per iteration, including under an unsolicited byte flood. */
        for (int i = 0; i < USB_COMMAND_LINE_SIZE; i++) {
            unsigned char byte;
            if (uart_poll_in(serial, &byte)) {
                break;
            }
            if (!connected) {
                continue;
            }
            int frame = usb_command_feed(&reader, byte);
            if (frame < 0) {
                session.armed_until = 0;
                held_key = 0;
                pending_release |= 3;
                reply("ERR FRAME");
            } else if (frame > 0) {
                struct usb_command_result result =
                    usb_command_parse(&session, reader.line, k_uptime_get());
                int err = execute(&result, session.armed_until);
                if (err || (!session.armed_until && held_key)) {
                    session.armed_until = 0;
                    held_key = 0;
                    pending_release |= 3;
                }
                reply(err ? "ERR HID" : result.reply);
            }
        }
        k_msleep(1);
    }
}

K_THREAD_DEFINE(usb_command_thread, 2048, command_thread, NULL, NULL, NULL, 10, 0, 100);
