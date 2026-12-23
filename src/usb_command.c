#include <errno.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/usb/class/usb_hid.h>
#include <zephyr/usb/usb_ch9.h>
#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/hid.h>
#include <zmk/keymap.h>
#include <zmk/usb.h>

#include "usb_command_protocol.h"

#define STATUS_REPORT_ID USB_COMMAND_STATUS_REPORT_ID
#define STATUS_REPORT_SIZE USB_COMMAND_STATUS_REPORT_SIZE
#define STATUS_NAME_MAX USB_COMMAND_STATUS_NAME_MAX

#define JOYSTICK_REPORT_ID 4
#define JOYSTICK_BUTTON_BYTES 16
#define JOYSTICK_HAT_BYTES 2
#define JOYSTICK_REPORT_SIZE (1 + (USB_COMMAND_JOY_AXIS_COUNT * 2) + JOYSTICK_BUTTON_BYTES + JOYSTICK_HAT_BYTES)
#define MAX_HID_REPORT_SIZE 64

/* HID_0 remains entirely owned by ZMK. HID_1 never edits physical-key state.
 * Report ID 1: injected keyboard, Report ID 2: injected mouse,
 * Report ID 3: vendor-defined KeyBeacon layer/modifier status telemetry,
 * Report ID 4: 8-axis (16-bit), 128-button, 4-hat USB HID Flight Stick. */
static const uint8_t descriptor[] = {
    /* Report ID 1: Keyboard */
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, 0x01,
    0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00,
    0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x01,
    0x19, 0x00, 0x29, 0x73, 0x15, 0x00, 0x25, 0x73,
    0x75, 0x08, 0x95, 0x06, 0x81, 0x00, 0xc0,
    /* Report ID 2: Relative Mouse */
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x85, 0x02,
    0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01,
    0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01,
    0x95, 0x05, 0x81, 0x02, 0x75, 0x03, 0x95, 0x01,
    0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
    0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08,
    0x95, 0x03, 0x81, 0x06, 0xc0, 0xc0,
    /* Report ID 3: Vendor-defined KeyBeacon USB status (Usage Page 0xFF60, Usage 0x61) */
    0x06, 0x60, 0xff, 0x09, 0x61, 0xa1, 0x01, 0x85, STATUS_REPORT_ID,
    0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, STATUS_REPORT_SIZE - 1,
    0x09, 0x62, 0x81, 0x02,
    0x09, 0x63, 0xb1, 0x02,
    0xc0,
    /* Report ID 4: 8-axis (16-bit), 128-button, 4-hat USB HID Flight Stick */
    0x05, 0x01, 0x09, 0x04, 0xa1, 0x01, 0x85, JOYSTICK_REPORT_ID,
    /* 8 x 16-bit signed axes: X, Y, Z, Rx, Ry, Rz, Slider, Dial */
    0x05, 0x01,
    0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x33,
    0x09, 0x34, 0x09, 0x35, 0x09, 0x36, 0x09, 0x37,
    0x16, 0x01, 0x80, /* Logical Min (-32767) */
    0x26, 0xff, 0x7f, /* Logical Max (+32767) */
    0x75, 0x10,       /* Report Size (16) */
    0x95, 0x08,       /* Report Count (8) */
    0x81, 0x02,       /* Input (Data, Var, Abs) */
    /* 128 buttons (16 bytes) */
    0x05, 0x09,
    0x19, 0x01,             /* Usage Min (1) */
    0x2a, 0x80, 0x00,       /* Usage Max (128) */
    0x15, 0x00,             /* Logical Min (0) */
    0x25, 0x01,             /* Logical Max (1) */
    0x75, 0x01,             /* Report Size (1) */
    0x96, 0x80, 0x00,       /* Report Count (128) */
    0x81, 0x02,             /* Input (Data, Var, Abs) */
    /* 4 x 4-bit POV Hats (2 bytes; 0..7 = 0..315 deg, 8 = centered/null) */
    0x05, 0x01,
    0x09, 0x39, 0x09, 0x39, 0x09, 0x39, 0x09, 0x39,
    0x15, 0x00,             /* Logical Min (0) */
    0x25, 0x07,             /* Logical Max (7) */
    0x35, 0x00,             /* Physical Min (0) */
    0x46, 0x3b, 0x01,       /* Physical Max (315) */
    0x65, 0x14,             /* Unit (Degrees) */
    0x75, 0x04,             /* Report Size (4) */
    0x95, 0x04,             /* Report Count (4) */
    0x81, 0x42,             /* Input (Data, Var, Abs, Null State) */
    0x65, 0x00,             /* Reset Unit */
    0x35, 0x00, 0x45, 0x00, /* Reset Physical Min/Max */
    0xc0,
};

static const struct device *hid;
static const struct device *serial = DEVICE_DT_GET(DT_CHOSEN(sofle_usb_command_uart));
static K_SEM_DEFINE(hid_ready, 1, 1);
static atomic_t status_dirty = ATOMIC_INIT(1);
static uint8_t pending_release; /* bit 0: keyboard, bit 1: mouse, bit 2: joystick */
static uint8_t held_key;

/* Flight axes 0..5 default to 0 (neutral). Limiter axes 6..7 (Slider/Dial) default to +32767 (100%)
 * so binding v_accel_range_abs / v_ifcs_speed_limiter_abs never traps a ship at 0% on boot. */
static int16_t joy_axes[USB_COMMAND_JOY_AXIS_COUNT] = {
    0, 0, 0, 0, 0, 0, USB_COMMAND_JOY_AXIS_MAX, USB_COMMAND_JOY_AXIS_MAX,
};
static uint8_t joy_buttons[JOYSTICK_BUTTON_BYTES];
static uint8_t joy_hats[USB_COMMAND_JOY_HAT_MAX] = {
    USB_COMMAND_JOY_HAT_CENTER, USB_COMMAND_JOY_HAT_CENTER,
    USB_COMMAND_JOY_HAT_CENTER, USB_COMMAND_JOY_HAT_CENTER,
};

static void build_status_report(uint8_t out[STATUS_REPORT_SIZE]) {
    memset(out, 0, STATUS_REPORT_SIZE);
    zmk_keymap_layer_index_t layer_index = zmk_keymap_highest_layer_active();
    zmk_keymap_layer_id_t layer_id = zmk_keymap_layer_index_to_id(layer_index);
    const char *name = zmk_keymap_layer_name(layer_id);

    out[0] = STATUS_REPORT_ID;
    out[1] = 'K';
    out[2] = 'B';
    out[3] = (uint8_t)layer_index;
    out[4] = (uint8_t)zmk_hid_get_explicit_mods();
    if (name && name[0] != '\0') {
        size_t len = strnlen(name, STATUS_NAME_MAX);
        memcpy(&out[5], name, len);
    }
}

static int layer_status_listener(const zmk_event_t *eh) {
    ARG_UNUSED(eh);
    atomic_set(&status_dirty, 1);
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(sofle_layer_status, layer_status_listener);
ZMK_SUBSCRIPTION(sofle_layer_status, zmk_layer_state_changed);
ZMK_SUBSCRIPTION(sofle_layer_status, zmk_keycode_state_changed);

static struct k_spinlock layer_cmd_lock;
static struct usb_hid_layer_cmd pending_layer_cmd;

static zmk_keymap_layer_id_t resolve_layer_cmd(const struct usb_hid_layer_cmd *cmd) {
    if (cmd->op == USB_HID_LAYER_OP_SET_BASE_INDEX) {
        if (cmd->layer_index >= ZMK_KEYMAP_LAYERS_LEN) {
            return ZMK_KEYMAP_LAYER_ID_INVAL;
        }
        return zmk_keymap_layer_index_to_id(cmd->layer_index);
    }
    if (cmd->op == USB_HID_LAYER_OP_SET_BASE_NAME) {
        for (zmk_keymap_layer_index_t idx = 0; idx < ZMK_KEYMAP_LAYERS_LEN; idx++) {
            zmk_keymap_layer_id_t id = zmk_keymap_layer_index_to_id(idx);
            if (id == ZMK_KEYMAP_LAYER_ID_INVAL) {
                continue;
            }
            const char *name = zmk_keymap_layer_name(id);
            if (name && usb_hid_layer_name_eq(name, cmd->layer_name)) {
                return id;
            }
        }
        const char *p = cmd->layer_name;
        if (p[0] == 'L' || p[0] == 'l') {
            p++;
        }
        if (p[0] >= '0' && p[0] <= '9') {
            unsigned int idx = 0;
            bool ok = true;
            for (; *p; p++) {
                if (*p < '0' || *p > '9') {
                    ok = false;
                    break;
                }
                idx = idx * 10 + (unsigned int)(*p - '0');
                if (idx >= ZMK_KEYMAP_LAYERS_LEN) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                return zmk_keymap_layer_index_to_id((zmk_keymap_layer_index_t)idx);
            }
        }
    }
    return ZMK_KEYMAP_LAYER_ID_INVAL;
}

static void layer_cmd_work_handler(struct k_work *work) {
    ARG_UNUSED(work);
    struct usb_hid_layer_cmd cmd = {0};
    k_spinlock_key_t key = k_spin_lock(&layer_cmd_lock);
    cmd = pending_layer_cmd;
    pending_layer_cmd.op = USB_HID_LAYER_OP_NONE;
    k_spin_unlock(&layer_cmd_lock, key);

    if (cmd.op == USB_HID_LAYER_OP_NONE) {
        return;
    }
    zmk_keymap_layer_id_t target_id = resolve_layer_cmd(&cmd);
    if (target_id == ZMK_KEYMAP_LAYER_ID_INVAL) {
        return;
    }

    zmk_keymap_layer_id_t default_id = zmk_keymap_layer_default();
    zmk_keymap_layers_state_t locks = zmk_keymap_layer_locks();

    /* Clear locked non-default layers (e.g. Game + Game Arrows) without
     * disturbing momentary holds (Code / Nav) during window switches. */
    for (int idx = ZMK_KEYMAP_LAYERS_LEN - 1; idx >= 0; idx--) {
        zmk_keymap_layer_id_t id = zmk_keymap_layer_index_to_id((zmk_keymap_layer_index_t)idx);
        if (id == ZMK_KEYMAP_LAYER_ID_INVAL || id == default_id || id == target_id) {
            continue;
        }
        if (locks & BIT(id)) {
            zmk_keymap_layer_deactivate(id, true);
        }
    }
    if (target_id != default_id && !(locks & BIT(target_id))) {
        zmk_keymap_layer_activate(target_id, true);
    }
    atomic_set(&status_dirty, 1);
}

static K_WORK_DEFINE(layer_cmd_work, layer_cmd_work_handler);

static int get_report(const struct device *dev, struct usb_setup_packet *setup,
                      int32_t *len, uint8_t **data) {
    ARG_UNUSED(dev);
    if ((setup->wValue & 0xFF) != STATUS_REPORT_ID) {
        return -ENOTSUP;
    }
    static uint8_t feature_buf[STATUS_REPORT_SIZE];
    build_status_report(feature_buf);
    *data = feature_buf;
    *len = sizeof(feature_buf);
    return 0;
}

static int set_report(const struct device *dev, struct usb_setup_packet *setup,
                      int32_t *len, uint8_t **data) {
    ARG_UNUSED(dev);
    /* wValue high byte = report type (3 = Feature), low byte = report ID. */
    if (((setup->wValue >> 8) != 3) || ((setup->wValue & 0xFF) != STATUS_REPORT_ID)) {
        return -ENOTSUP;
    }
    if (!len || *len <= 0 || !data || !*data) {
        return -EINVAL;
    }
    struct usb_hid_layer_cmd cmd = {0};
    if (!usb_hid_layer_cmd_parse(*data, (size_t)*len, &cmd)) {
        return -EINVAL;
    }
    k_spinlock_key_t key = k_spin_lock(&layer_cmd_lock);
    pending_layer_cmd = cmd;
    k_spin_unlock(&layer_cmd_lock, key);
    k_work_submit(&layer_cmd_work);
    return 0;
}

static void in_ready(const struct device *dev) { k_sem_give(&hid_ready); }

static const struct hid_ops hid_ops = {
    .get_report = get_report,
    .set_report = set_report,
    .int_in_ready = in_ready,
};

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
    static uint8_t transfer_buffer[MAX_HID_REPORT_SIZE];
    if (size > sizeof(transfer_buffer) || !zmk_usb_is_hid_ready() ||
        zmk_usb_get_status() == USB_DC_SUSPEND) {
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

static bool joystick_has_active_inputs(void) {
    for (int i = 0; i < 6; i++) {
        if (joy_axes[i] != 0) {
            return true;
        }
    }
    for (int i = 0; i < JOYSTICK_BUTTON_BYTES; i++) {
        if (joy_buttons[i] != 0) {
            return true;
        }
    }
    for (int i = 0; i < USB_COMMAND_JOY_HAT_MAX; i++) {
        if (joy_hats[i] != USB_COMMAND_JOY_HAT_CENTER) {
            return true;
        }
    }
    return false;
}

static int send_joystick_report(void) {
    uint8_t report[JOYSTICK_REPORT_SIZE];
    report[0] = JOYSTICK_REPORT_ID;
    for (int i = 0; i < USB_COMMAND_JOY_AXIS_COUNT; i++) {
        uint16_t raw = (uint16_t)joy_axes[i];
        report[1 + (i * 2)] = (uint8_t)(raw & 0xFF);
        report[2 + (i * 2)] = (uint8_t)((raw >> 8) & 0xFF);
    }
    memcpy(&report[1 + (USB_COMMAND_JOY_AXIS_COUNT * 2)], joy_buttons, JOYSTICK_BUTTON_BYTES);
    const int hat_offset = 1 + (USB_COMMAND_JOY_AXIS_COUNT * 2) + JOYSTICK_BUTTON_BYTES;
    report[hat_offset] = (uint8_t)((joy_hats[0] & 0x0F) | ((joy_hats[1] & 0x0F) << 4));
    report[hat_offset + 1] = (uint8_t)((joy_hats[2] & 0x0F) | ((joy_hats[3] & 0x0F) << 4));

    int err = write_report(report, sizeof(report));
    if (!err) {
        if (joystick_has_active_inputs()) {
            pending_release |= 4;
        } else {
            pending_release &= ~4;
        }
    }
    return err;
}

static void set_joy_button_bit(int btn, bool pressed) {
    int idx = btn - 1;
    uint8_t mask = (uint8_t)(1U << (idx & 7));
    if (pressed) {
        joy_buttons[idx >> 3] |= mask;
    } else {
        joy_buttons[idx >> 3] &= (uint8_t)~mask;
    }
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

static int release_joystick(void) {
    if (pending_release & 4) {
        for (int i = 0; i < 6; i++) {
            joy_axes[i] = 0;
        }
        memset(joy_buttons, 0, sizeof(joy_buttons));
        for (int i = 0; i < USB_COMMAND_JOY_HAT_MAX; i++) {
            joy_hats[i] = USB_COMMAND_JOY_HAT_CENTER;
        }
        return send_joystick_report();
    }
    return 0;
}

static int release_inputs(void) {
    int err = release_keyboard();
    if (err) {
        return err;
    }
    err = release_mouse();
    if (err) {
        return err;
    }
    return release_joystick();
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
        pending_release |= 7;
        return release_inputs();
    }
    if (command->kind == USB_COMMAND_KEY_UP) {
        held_key = 0;
        pending_release |= 1;
        return release_keyboard();
    }
    if (command->kind == USB_COMMAND_JOY_RESET) {
        pending_release |= 4;
        return release_joystick();
    }
    if (command->kind == USB_COMMAND_NONE) {
        return 0;
    }
    bool is_mouse = command->kind == USB_COMMAND_MOVE ||
                    command->kind == USB_COMMAND_CLICK ||
                    command->kind == USB_COMMAND_SCROLL;
    bool is_joystick = command->kind == USB_COMMAND_JOY_AXES ||
                       command->kind == USB_COMMAND_JOY_AXIS ||
                       command->kind == USB_COMMAND_JOY_TAP ||
                       command->kind == USB_COMMAND_JOY_BTN ||
                       command->kind == USB_COMMAND_JOY_HAT ||
                       command->kind == USB_COMMAND_JOY_HAT_TAP;
    if (is_mouse) {
        if (pending_release & 2) {
            return -EBUSY;
        }
    } else if (!is_joystick) {
        if (pending_release & 1) {
            return -EBUSY;
        }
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
    case USB_COMMAND_JOY_AXES:
        for (int i = 0; i < command->axis_count && i < USB_COMMAND_JOY_AXIS_COUNT; i++) {
            joy_axes[i] = command->axes[i];
        }
        return send_joystick_report();
    case USB_COMMAND_JOY_AXIS:
        joy_axes[command->first] = (int16_t)command->second;
        return send_joystick_report();
    case USB_COMMAND_JOY_BTN:
        set_joy_button_bit(command->first, command->second != 0);
        return send_joystick_report();
    case USB_COMMAND_JOY_TAP:
        set_joy_button_bit(command->first, true);
        pending_release |= 4;
        err = send_joystick_report();
        if (!err) {
            err = wait_guarded(command->hold_ms, lease_end);
        }
        set_joy_button_bit(command->first, false);
        {
            int release_err = send_joystick_report();
            return err ? err : release_err;
        }
    case USB_COMMAND_JOY_HAT:
        joy_hats[command->first - 1] = (uint8_t)command->second;
        return send_joystick_report();
    case USB_COMMAND_JOY_HAT_TAP:
        joy_hats[command->first - 1] = (uint8_t)command->second;
        pending_release |= 4;
        err = send_joystick_report();
        if (!err) {
            err = wait_guarded(command->hold_ms, lease_end);
        }
        joy_hats[command->first - 1] = USB_COMMAND_JOY_HAT_CENTER;
        {
            int release_err = send_joystick_report();
            return err ? err : release_err;
        }
    default:
        return 0;
    }
    /* Even ambiguous failures must be followed by neutral keyboard report, never a retry. */
    int release_err = release_keyboard();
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
    bool was_usb_ready = false;
    uint8_t last_status[STATUS_REPORT_SIZE] = {0};
    bool has_sent_status = false;
    bool has_sent_init_joy = false;
    for (;;) {
        bool connected = port_connected();
        if (connected != was_connected) {
            session.armed_until = 0;
            memset(&reader, 0, sizeof(reader));
            held_key = 0;
            pending_release |= 7;
            was_connected = connected;
        }
        enum usb_dc_status_code usb_status = zmk_usb_get_status();
        if (usb_status == USB_DC_RESET || usb_status == USB_DC_DISCONNECTED) {
            /* Bus reset cancels DMA. Serial DTR changes alone do not. */
            k_sem_give(&hid_ready);
            has_sent_status = false;
            has_sent_init_joy = false;
        }
        bool usb_ready = zmk_usb_is_hid_ready() && usb_status != USB_DC_SUSPEND;
        if (usb_ready && !was_usb_ready) {
            atomic_set(&status_dirty, 1);
            has_sent_init_joy = false;
        }
        was_usb_ready = usb_ready;
        if (usb_ready && !has_sent_init_joy) {
            if (send_joystick_report() == 0) {
                has_sent_init_joy = true;
            }
        }
        if (usb_ready && atomic_cas(&status_dirty, 1, 0)) {
            uint8_t status_report[STATUS_REPORT_SIZE];
            build_status_report(status_report);
            if (!has_sent_status || memcmp(status_report, last_status, sizeof(status_report)) != 0) {
                if (write_report(status_report, sizeof(status_report)) == 0) {
                    memcpy(last_status, status_report, sizeof(status_report));
                    has_sent_status = true;
                } else {
                    atomic_set(&status_dirty, 1);
                }
            }
        }
        if (session.armed_until && k_uptime_get() >= session.armed_until) {
            session.armed_until = 0;
            held_key = 0;
            pending_release |= 7;
        }
        /* Serial close or lease expiry disarms commands, and never stops HID release retries. */
        if (zmk_usb_is_hid_ready() && zmk_usb_get_status() != USB_DC_SUSPEND) {
            if (!held_key) {
                release_keyboard();
            }
            release_mouse();
            if (!session.armed_until) {
                release_joystick();
            }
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
                pending_release |= 7;
                reply("ERR FRAME");
            } else if (frame > 0) {
                struct usb_command_result result =
                    usb_command_parse(&session, reader.line, k_uptime_get());
                int err = execute(&result, session.armed_until);
                if (err || (!session.armed_until && held_key)) {
                    session.armed_until = 0;
                    held_key = 0;
                    pending_release |= 7;
                }
                reply(err ? "ERR HID" : result.reply);
            }
        }
        k_msleep(1);
    }
}

K_THREAD_DEFINE(usb_command_thread, 2048, command_thread, NULL, NULL, NULL, 10, 0, 100);
