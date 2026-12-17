/* Linux gamepads shared by Startup and the T113 NDS input thread. */
#ifndef T113_GAMEPAD_H
#define T113_GAMEPAD_H
#include <linux/input.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/ioctl.h>

enum pad_button {
    PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, PAD_A, PAD_B, PAD_X, PAD_Y,
    PAD_L, PAD_R, PAD_L2, PAD_R2, PAD_START, PAD_SELECT, PAD_MENU, PAD_COUNT
};

struct gamepad {
    struct input_absinfo axis[2];
    unsigned keys, hat, stick;
    bool dropped;
};

static inline bool pad_probe(int fd, struct gamepad *pad)
{
    unsigned char keys[(KEY_CNT+7)/8] = {0};
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) < 0 ||
        !(keys[BTN_SOUTH/8] & (1u << (BTN_SOUTH%8))) ||
        !(keys[BTN_EAST/8] & (1u << (BTN_EAST%8)))) return false;
    *pad = (struct gamepad){0};
    for (int i = 0; i < 2; i++)
        ioctl(fd, EVIOCGABS(ABS_X+i), &pad->axis[i]);
    return true;
}

static inline unsigned pad_held(const struct gamepad *pad)
{
    return pad->keys | pad->hat | pad->stick;
}

/* Aggregate the stick and digital pad so releasing one doesn't cancel
 * the other. Hysteresis avoids movement from stick noise near center. */
static inline void pad_event(struct gamepad *pad, const struct input_event *ev)
{
    static const unsigned codes[PAD_COUNT] = {
        BTN_DPAD_UP, BTN_DPAD_DOWN, BTN_DPAD_LEFT, BTN_DPAD_RIGHT,
        BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR,
        BTN_TL2, BTN_TR2, BTN_START, BTN_SELECT, BTN_MODE
    };
    if (ev->type == EV_SYN && ev->code == SYN_DROPPED) {
        pad->dropped = true;
        pad->keys = pad->hat = pad->stick = 0;
    }
    if (pad->dropped) {
        if (ev->type == EV_SYN && ev->code == SYN_REPORT) pad->dropped = false;
        return;
    }
    if (ev->type == EV_KEY && ev->value != 2) {
        for (int i = 0; i < PAD_COUNT; i++) {
            if (codes[i] != ev->code) continue;
            if (ev->value) pad->keys |= 1u << i;
            else pad->keys &= ~(1u << i);
            break;
        }
    }
    if (ev->type != EV_ABS) return;
    bool hat = ev->code == ABS_HAT0X || ev->code == ABS_HAT0Y;
    if (!hat && ev->code != ABS_X && ev->code != ABS_Y) return;
    int vertical = ev->code == ABS_Y || ev->code == ABS_HAT0Y;
    unsigned neg = 1u << (vertical ? PAD_UP : PAD_LEFT);
    unsigned pos = 1u << (vertical ? PAD_DOWN : PAD_RIGHT);
    unsigned *bits = hat ? &pad->hat : &pad->stick;
    int64_t value = ev->value;
    if (!hat) {
        const struct input_absinfo *a = &pad->axis[vertical];
        int64_t span = (int64_t)a->maximum - a->minimum;
        if (span <= 0) return;
        value = (2 * value - a->maximum - a->minimum) * 100 / span;
        int threshold = (*bits & (neg | pos)) ? 35 : 55;
        if (value > -threshold && value < threshold) value = 0;
    }
    *bits = (*bits & ~(neg | pos)) | (value < 0 ? neg : value > 0 ? pos : 0);
}
#endif
