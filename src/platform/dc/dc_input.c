/*
 * Time and the controller (pad_sdl.c and plat_sdl.c on the PC). A B X Y are
 * Cross, Circle, Square, Triangle by place; the triggers are L1 and R1 in
 * menus and the L2/R2 pedals in a race.
 */
#include <arch/timer.h>
#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <kos/thread.h>
#include <string.h>
#include "pad_config.h"
#include "plat_sdl.h"
#include "platform/platform.h"
#include "platform/switch_profile.h"

uint64_t plat_time_ns(void)
{
    return timer_ns_gettime64();
}
void plat_sleep_ms(uint32_t ms)
{
    SWP_PUSH(SWP_IDLE);
    if (ms)
        thd_sleep(ms);
    else
        thd_pass();
    SWP_POP();
}

static const cont_state_t *controller(int port)
{
    maple_device_t *d = port >= 0 && port < 2 ? maple_enum_type(port, MAPLE_FUNC_CONTROLLER) : NULL;
    return d ? (const cont_state_t *)maple_dev_status(d) : NULL;
}

int plat_input_init(void)
{
    return 0;
}

/* the DC's buttons, the PS2's, the position names */
static const struct {
    uint32_t dc;
    int ps2, place;
    unsigned menu;    /* plat_sdl_menu_buttons' bit */
    int key, engine;  /* a menu key, and the engine's keysym */
    int pressed_too;  /* whether the keysym is sent on the press as well */
} buttons[] = {
    {CONT_DPAD_UP, GT4_PAD_UP, PLAT_PAD_DPAD_UP, 1, PLAT_KEYCODE_UP, 0xff52, 0},
    {CONT_DPAD_DOWN, GT4_PAD_DOWN, PLAT_PAD_DPAD_DOWN, 2, PLAT_KEYCODE_DOWN, 0xff54, 0},
    {CONT_DPAD_LEFT, GT4_PAD_LEFT, PLAT_PAD_DPAD_LEFT, 4, PLAT_KEYCODE_LEFT, 0xff51, 0},
    {CONT_DPAD_RIGHT, GT4_PAD_RIGHT, PLAT_PAD_DPAD_RIGHT, 8, PLAT_KEYCODE_RIGHT, 0xff53, 0},
    {CONT_A, GT4_PAD_CROSS, PLAT_PAD_A, 0x10000, PLAT_KEYCODE_RETURN, 0xff0d, 0},
    {CONT_B, GT4_PAD_CIRCLE, PLAT_PAD_B, 0x20000, PLAT_KEYCODE_ESCAPE, 0xff1b, 0},
    {CONT_X, GT4_PAD_SQUARE, PLAT_PAD_X, 0x8000, PLAT_KEYCODE_INSERT, 0xff63, 0},
    {CONT_Y, GT4_PAD_TRIANGLE, PLAT_PAD_Y, 0x4000, PLAT_KEYCODE_F4, 0xff8d, 0},
    {CONT_START, GT4_PAD_START, PLAT_PAD_START, 0x80000, 0, 0xff13, 1},
};
enum { NBUTTONS = sizeof buttons / sizeof buttons[0] };

static float stick(int v)
{
    float f = v < 0 ? v / 128.f : v / 127.f;
    return f > -.08f && f < .08f ? 0 : f;
}

int plat_input_poll(int index, plat_pad_state *out)
{
    const cont_state_t *c = controller(index);
    memset(out, 0, sizeof *out);
    if (!c)
        return 0;
    for (int i = 0; i < NBUTTONS; i++)
        if (c->buttons & buttons[i].dc)
            out->buttons |= 1u << buttons[i].ps2;
    out->axes[0] = stick(c->joyx);
    out->axes[1] = stick(c->joyy);
    out->axes[4] = c->ltrig < 13 ? 0 : c->ltrig / 255.f;
    out->axes[5] = c->rtrig < 13 ? 0 : c->rtrig / 255.f;
    if (c->ltrig >= 128)
        out->buttons |= 1u << GT4_PAD_L2;
    if (c->rtrig >= 128)
        out->buttons |= 1u << GT4_PAD_R2;
    return 1;
}

unsigned plat_sdl_menu_buttons(void)
{
    const cont_state_t *c = controller(0);
    unsigned out = 0;
    for (int i = 0; c && i < NBUTTONS; i++)
        if (c->buttons & buttons[i].dc)
            out |= buttons[i].menu;
    if (c && c->ltrig >= 128)
        out |= 0x100;
    if (c && c->rtrig >= 128)
        out |= 0x800;
    return out;
}

unsigned plat_sdl_menu_directions(int desktop_keys)
{
    const cont_state_t *c = controller(0);
    (void)desktop_keys;
    if (!c)
        return 0;
    float x = stick(c->joyx), y = stick(c->joyy);
    return (x <= -.5f ? 4u : 0) | (x >= .5f ? 8u : 0) | (y <= -.5f ? 1u : 0) | (y >= .5f ? 2u : 0);
}

int plat_pad_button(int port, int button)
{
    const cont_state_t *c = controller(port);
    for (int i = 0; c && i < NBUTTONS; i++)
        if (buttons[i].place == button)
            return (c->buttons & buttons[i].dc) != 0;
    if (c && button == PLAT_PAD_LEFTSHOULDER)
        return c->ltrig >= 128;
    if (c && button == PLAT_PAD_RIGHTSHOULDER)
        return c->rtrig >= 128;
    return 0;
}

int plat_pad_id(int port)
{
    return controller(port) ? port : -1;
}

const uint8_t *plat_key_state(void)
{
    static const uint8_t none[PLAT_KEY_COUNT];
    return none;
}

static int injected[16], ninjected;
void plat_inject_key(int keycode)
{
    if (ninjected < 16)
        injected[ninjected++] = keycode;
}

/* One change of the pad per call, as the menus take events. */
int plat_poll_key(plat_key_event *ev)
{
    static uint32_t held;
    static int triggers[2], lean[2];
    const cont_state_t *c = controller(0);
    memset(ev, 0, sizeof *ev);
    ev->pad = 1;
    if (ninjected) {
        ev->pad = 0;
        ev->key = injected[0];
        memmove(injected, injected + 1, (size_t)--ninjected * sizeof injected[0]);
        return 1;
    }
    for (int i = 0; i < NBUTTONS; i++) {
        uint32_t now = c ? c->buttons & buttons[i].dc : 0;
        if (now == (held & buttons[i].dc))
            continue;
        held ^= buttons[i].dc;
        ev->release = !now;
        ev->key = now ? buttons[i].key : 0;
        ev->ps2key = !now || buttons[i].pressed_too ? buttons[i].engine : 0;
        return 1;
    }
    for (int i = 0; i < 2; i++) {
        int now = c && (i ? c->rtrig : c->ltrig) >= 128;
        if (now == triggers[i])
            continue;
        triggers[i] = now;
        ev->release = !now;
        ev->ps2key = i ? 0xffd2 : 0xffc8;
        return 1;
    }
    for (int i = 0; i < 2; i++) { /* the stick: a push past half, let go under three tenths */
        float v = c ? stick(i ? c->joyy : c->joyx) : 0;
        int side = v <= -.5f ? -1 : v >= .5f ? 1 : lean[i] && v * lean[i] > .3f ? lean[i] : 0;
        int before = lean[i];
        lean[i] = side;
        if (!side || side == before)
            continue;
        ev->key = i ? (side < 0 ? PLAT_KEYCODE_UP : PLAT_KEYCODE_DOWN)
                    : (side < 0 ? PLAT_KEYCODE_LEFT : PLAT_KEYCODE_RIGHT);
        return 1;
    }
    ev->pad = 0;
    return 0;
}
