#include "hud_font.h"

static char lab_see_line[96];
static unsigned lab_pass_hold[MOON_MAX_CARS];
#include "race_hud_oil.h"
/* the display's car icon (RaceDisplay +0x2D14): func_003A6678 draws the
   car's 96x64 picture (func_004997B0 2, 0x60, 0x40), CarIconMaker's first
   per car (00393B70: 00393D20 mode 0, in perspective from the front
   three-quarter), not the results' 64x32 side view (mode 1) */
static void hud_icon(void *user, int car, float x, float y, float w, float h, float opacity)
{
    race_game *g = user;
    race_view_draw_icon_front_alpha(g->view, car, x, y, w, h, opacity);
}

static int prepare_hud(race_game *g)
{
    /* Headless simulation tests have no renderer to receive font textures. */
#ifndef __SWITCH__
    if (!plat_window_size(NULL, NULL))
        return 1;
#endif
    if (g->split)
        return 1;
    if (!g->hud)
        g->hud = race_hud_open(g->vol);
    race_hud_set_icon(g->hud, hud_icon, g);
    if (g->hud_course[0]) {
        race_hud_set_course(g->hud, g->hud_course);
        g->hud_course[0] = 0;
    }
    return race_hud_prepare_next_font(g->hud);
}

static void draw_icon(void *user, int car, float x, float y, float w, float h,
                      const uint8_t color[4])
{
    race_game *g = user;
    (void)color;
    race_view_draw_icon(g->view, car, x, y, w, h);
}

static void draw_license_screen(void *user, float x, float y, float w, float h)
{
    race_game *g = user;
    int32_t state;
    uint32_t time;
    if (!race_game_license_result(g, &state, &time) || state > 0 || !g->license_screen)
        return;
    /* 0033F2E8 consumes the previous callback's Scene parameters;
       003E0E38 then multiplies Result+568 by .98 and publishes for next
       frame. LUT is cached by the GPU; no readback or image allocation. */
    int options[4];
    float parameters[6];
    uint8_t mix[3][3];
    race_pause_display_options(options);
    gt4_license_image_options(options, parameters);
    if (!g->license_image_valid || memcmp(options, g->license_image_options, sizeof options)) {
        gt4_license_image_lut(parameters, g->license_image_lut);
        memcpy(g->license_image_options, options, sizeof options);
        g->license_image_valid = 1;
    }
    gt4_license_image_mix(parameters[5] * g->license_saturation, mix);
    if (g->license_image_active)
        video_license_image(g->license_screen, x, y, w, h, g->license_image_lut, mix);
    else {
        const uint8_t white[4] = {255, 255, 255, 255};
        plat_draw_quad(g->license_screen, x, y, w, h, 0, 1, 1, 0, white);
    }
    g->license_image_active = 1;
    g->license_saturation = gt4_license_image_decay(g->license_saturation);
}

#include "race_game_result_assets.inc"

/* the pause menu over the race or the replay */
static void draw_pause(race_game *g, double dt)
{
    if (!g->pause)
        return;
    race_pause_update(g->pause, dt);
    race_pause_draw(g->pause);
    int state = race_pause_state(g->pause);
    if (state == RACE_PAUSE_EXIT)
        g->quit = 1;
    if (state != RACE_PAUSE_OPEN) {
        race_pause_close(g->pause);
        g->pause = NULL;
        race_audio_pause(g->audio, 0);
    }
    if (state == RACE_PAUSE_RETRY) {
        g->retry_requested = 1; /* app owns the loading transition, as on Start */
    }
}

/* over the replay: the plate a while after a button, the hold */
static void replay_overlay(race_game *g)
{
    if (g->label && g->label_v > 0) {
        race_hud_draw_replay(g->hud, g->label, g->label_v, 0);
    }
    if (g->held)
        race_hud_draw_simple_pause(g->hud);
}

#include "race_game_results.inc"

static void split_hud(race_game *g, double dt)
{
    for (int i = 0; i < 2; i++) {
        race_hud **h = i ? &g->hud_2p : &g->hud;
        if (!*h) {
            *h = race_hud_open(g->vol);
            race_hud_set_course(*h, g->last_course);
        }
        gt4_race_hud r;
        race_hud_state s = {0};
        if (!*h || !gt4_race_run_hud(g->run, i, &r))
            continue;
        s.display_hidden = ~menu_race_display_flags(NULL);
        s.rank = r.rank;
        s.cars = 2;
        s.map_cars = 2;
        s.lap = r.lap;
        s.laps = r.laps;
        s.lap_time = r.lap_time;
        s.best_lap = r.best_lap;
        s.last_lap = r.last_lap;
        s.speed = r.speed;
        s.rpm = r.rpm;
        s.gear = r.gear;
        s.suggested_gear = r.suggested_gear;
        s.suggested_gear_flash = r.suggested_gear_flash;
        s.throttle = r.throttle;
        s.brake = r.brake;
        s.replay = g->replaying;
        s.side_g = r.side_g;
        s.shift_lamp = r.shift_lamp;
        s.fuel = r.fuel;
        s.fuel_cap = r.fuel_cap;
        s.has_boost = r.has_boost;
        s.boost = r.boost;
        memcpy(s.tire_rgb, r.tire_rgb, sizeof s.tire_rgb);
        s.rev_limit = r.rev_limit;
        {
            uint32_t car = gt4_race_run_car(g->run, i);
            s.oil_sign = race_hud_oil_sign_settings(GT4_F32(car + CAR_ENGINE_WEAR + 8),
                                           GT4_F32(0x00620340u), GT4_U8(0x00620DA4u),
                                           GT4_U8(0x00620DB0u));
        }
        s.aid = r.aid;
        s.brake_lock = r.brake_lock;
        s.driving = r.driving;
        s.start_frames = r.start_frames;
        s.count_frames = r.count_frames;
        s.rolling = r.rolling;
        s.start_seconds = r.start_seconds;
        s.intro_elapsed = r.intro_elapsed;
        s.finished = r.finished;
        s.speed_scale = (float)(r.speed_steps * (g->unit == 1 ? 50 : 80));
        s.tacho_scale = r.tacho_scale;
        s.odometer = r.odometer;
        s.unit = g->unit;
        s.signal = r.signal;
        /* 003A2360 mode 8: dedicated horizontal Battle2P layout. */
        s.split = 1;
        s.player = i;
        s.panel = 0;
        for (int j = 0; j < s.cars && j < MOON_MAX_CARS; j++)
            s.map_show[j] = gt4_race_run_xy(g->run, j, &s.map_x[j], &s.map_y[j]);
        plat_video_set_view(640, 448);
        video_ui_panel(i * 224.f, 224);
        race_hud_draw(*h, &s, g->pause ? 0.f : (float)dt);
        video_ui_panel(0, 0);
    }
    plat_video_set_view(640, 448);
    /* Keep each driver's view until both original finish flags are set.
       A: Battle2P result activation ordering still needs a world oracle. */
    if (!g->replaying && gt4_race_run_finished(g->run) && GT4_U8(player_2p + 0x5b6))
        draw_result(g, 2, dt);
    draw_pause(g, dt);
}

/* A dark rounded-ish box: two crossed rectangles give the corners a
   chamfer without a texture. */
static void lab_round_rect(float x, float y, float w, float h, const uint8_t c[4])
{
    const float r = 8.f;
    plat_draw_quad(NULL, x + r, y, w - 2 * r, h, 0, 0, 1, 1, c);
    plat_draw_quad(NULL, x, y + r, w, h - 2 * r, 0, 0, 1, 1, c);
}

static void lab_fit(race_hud *h, const char *spec, const char *s, float maxw, char *out,
                    size_t n)
{
    size_t len = strlen(s);
    if (len >= n)
        len = n - 1;
    while (len > 0) {
        memcpy(out, s, len);
        out[len] = 0;
        if (race_hud_text_width(h, spec, out) <= maxw)
            return;
        len--;
    }
    out[0] = 0;
}

static void lab_draw_cursor(float x, float y)
{
    static const uint8_t black[4] = {0, 0, 0, 255};
    static const uint8_t white[4] = {255, 255, 255, 255};
    plat_draw_quad(NULL, x - 10.f, y - 1.5f, 20.f, 3.f, 0, 0, 1, 1, black);
    plat_draw_quad(NULL, x - 1.5f, y - 10.f, 3.f, 20.f, 0, 0, 1, 1, black);
    plat_draw_quad(NULL, x - 8.f, y - .5f, 16.f, 1.f, 0, 0, 1, 1, white);
    plat_draw_quad(NULL, x - .5f, y - 8.f, 1.f, 16.f, 0, 0, 1, 1, white);
}

/* The lab menu. The list names are the disc's own labels; the geometry
   comes from lab_layout_get(), the same table the mouse hit test reads. */
static void draw_lab_panel(race_game *g)
{
    static const char *const mode[5] = {"vanilla", "easy", "medium", "hard", "ruthless"};
    static const char *const label[LAB_ROWS] = {"TRACK", "CAR", "HERO", "OPPONENTS", "MODE",
                                                "AGGRESSION", "PHANTOMS", "CALC LOG", "ACT LOG"};
    static const uint8_t border[4] = {92, 120, 156, 255};
    static const uint8_t panel[4] = {12, 16, 24, 238};
    static const uint8_t hover[4] = {44, 74, 112, 245};
    static const uint8_t btn[4] = {34, 44, 62, 255};
    static const uint8_t btn_hot[4] = {70, 112, 168, 255};
    static const uint8_t white[4] = {255, 255, 255, 255};
    static const uint8_t dim[4] = {186, 216, 232, 255};
    const char *value[LAB_ROWS];
    char fit[LAB_ROWS][64], num[32];
    lab_layout l;
    if (!g || !g->lab_panel || !g->hud)
        return;
    race_lab_lists_load(g);
    lab_layout_get(&l);
    value[0] = g->lab_track >= 0 && g->lab_track < g->lab_track_count
                   ? g->lab_tracks[g->lab_track]
                   : "-";
    value[1] = g->lab_car >= 0 && g->lab_car < g->lab_car_count ? g->lab_cars[g->lab_car] : "-";
    value[2] = mode[g->lab_hero >= 0 && g->lab_hero < 5 ? g->lab_hero : 0];
    value[3] = mode[g->lab_opponents >= 0 && g->lab_opponents < 5 ? g->lab_opponents : 0];
    value[4] = mode[g->lab_mode >= 0 && g->lab_mode < 5 ? g->lab_mode : 0];
    snprintf(num, sizeof num, "%d", g->lab_aggression);
    value[5] = num;
    if (g->lab_opponents == 0) {
        value[6] = "0  (vanilla)";
    } else {
        snprintf(num, sizeof num, "%d", g->lab_phantoms);
        value[6] = num;
    }
    value[7] = g->lab_calc_on ? "on" : "off";
    value[8] = g->lab_act_on ? "on" : "off";
    /* border, then the dark body inset by 2 */
    lab_round_rect(l.x, l.y, l.w, l.h, border);
    lab_round_rect(l.x + 2.f, l.y + 2.f, l.w - 4.f, l.h - 4.f, panel);
    race_hud_text(g->hud, "hm_16#1*105,105", l.x + l.w * .5f, l.y + 14.f, 0xf, white, "AI LAB");
    race_hud_text(g->hud, "hm_16#1*72,72", l.x + l.w * .5f, l.y + 28.f, 0xf, dim,
                  "Tab close   Enter apply");
    for (int i = 0; i < LAB_ROWS; i++) {
        float top = l.row_top[i], mid = top + l.row_h * .5f;
        int greyed = i == 6 && g->lab_opponents == 0;
        if (i == g->lab_row)
            lab_round_rect(l.x + 8.f, top + 1.f, l.w - 16.f, l.row_h - 2.f, hover);
        race_hud_text(g->hud, "hm_16#1*72,72", l.x + 12.f, mid, 0xc, greyed ? dim : white,
                      label[i]);
        float lw = race_hud_text_width(g->hud, "hm_16#1*72,72", label[i]);
        float start = l.x + 18.f + lw + 12.f, end = l.arrow_l - 10.f;
        if (start > end)
            start = end;
        lab_fit(g->hud, "hm_16#1*72,72", value[i], end - start, fit[i], sizeof fit[i]);
        race_hud_text(g->hud, "hm_16#1*72,72", (start + end) * .5f, mid, 0xf,
                      (i == g->lab_row || !greyed) ? (i == g->lab_row ? white : dim) : dim,
                      fit[i]);
        race_hud_text(g->hud, "hm_16#1*72,72", l.arrow_l + l.arrow_w * .5f, mid, 0xf,
                      greyed ? dim : white, "<");
        race_hud_text(g->hud, "hm_16#1*72,72", l.arrow_r + l.arrow_w * .5f, mid, 0xf,
                      greyed ? dim : white, ">");
    }
    lab_round_rect(l.apply_x, l.apply_y, l.apply_w, l.apply_h,
                   g->lab_button == 0 ? btn_hot : btn);
    race_hud_text(g->hud, "hm_16#1*66,66", l.apply_x + l.apply_w * .5f,
                  l.apply_y + l.apply_h * .5f, 0xf, white, "APPLY + RESTART");
    lab_round_rect(l.close_x, l.close_y, l.close_w, l.close_h,
                   g->lab_button == 1 ? btn_hot : btn);
    race_hud_text(g->hud, "hm_16#1*66,66", l.close_x + l.close_w * .5f,
                  l.close_y + l.close_h * .5f, 0xf, white, "CLOSE");
    if (g->lab_mouse_seen)
        lab_draw_cursor(g->lab_mouse_x, g->lab_mouse_y);
}

/* --ai-lab's ACT log: the words, newest at the bottom, emitted only when the
   decision actually changes. */
static void lab_act_add(race_game *g, const char *text)
{
    int i;
    if (!g || !text)
        return;
    if (g->lab_act_n > 0) {
        int last = (g->lab_act_head + 4) % 5;
        if (strcmp(g->lab_act[last].text, text) == 0) {
            g->lab_act[last].alpha = 1.f;
            return;
        }
    }
    i = g->lab_act_head;
    snprintf(g->lab_act[i].text, sizeof g->lab_act[i].text, "%s", text);
    g->lab_act[i].alpha = 1.f;
    g->lab_act_head = (i + 1) % 5;
    if (g->lab_act_n < 5)
        g->lab_act_n++;
    if (getenv("MOON_AI_LAB_TRACE"))
        fprintf(stderr, "ai act: %s\n", text);
}

static const gt4_race_run *g_lab_aware_run;
static gt4_ai_awareness g_lab_aware;

/* Turn this frame's decisions into words. Every car is considered so the
   field-wide mode reads the same for officials and phantoms; the ring keeps
   the last five lines no matter how large the field is. */
static void lab_act_from_aware(race_game *g)
{
    int n = g_lab_aware.n;
    for (int i = 0; i < n; i++) {
        const gt4_ai_car *c = &g_lab_aware.car[i];
        int prev, prev_target;
        char text[128];
        if (!c->present)
            continue;
        prev = g->lab_ai_prev_decision[i];
        prev_target = g->lab_ai_prev_target[i];
        if (c->ahead_id != prev_target && c->ahead_id >= 0) {
            snprintf(text, sizeof text, "see car %d ahead (gap %.0fm)", c->ahead_id, c->gap);
            lab_act_add(g, text);
        }
        if (c->decision != prev) {
            const char *side = c->clear_r >= c->clear_l ? "right" : "left";
            if (c->decision >= 0 && c->decision < 6)
                g->lab_act_count[c->decision]++;
            switch (c->decision) {
            case GT4_AI_OVERTAKE:
                snprintf(text, sizeof text, "car %d: predict car %d closing %.0f km/h", c->id,
                         c->ahead_id, c->closing * 3.6f);
                lab_act_add(g, text);
                snprintf(text, sizeof text, "car %d: OVERTAKE decided: %s side, clear %.1fm",
                         c->id, side, c->margin);
                lab_act_add(g, text);
                snprintf(text, sizeof text, "car %d: committed before braking zone", c->id);
                lab_act_add(g, text);
                break;
            case GT4_AI_DEFEND:
                snprintf(text, sizeof text, "car %d: DEFEND: covering inside, one move", c->id);
                lab_act_add(g, text);
                break;
            case GT4_AI_ABORT:
                snprintf(text, sizeof text, "car %d: ABORT pass: clearance %.1fm < floor", c->id,
                         c->margin);
                lab_act_add(g, text);
                break;
            case GT4_AI_FOLLOW:
                snprintf(text, sizeof text, "car %d: FOLLOW car %d (gap %.0fm)", c->id,
                         c->ahead_id, c->gap);
                lab_act_add(g, text);
                break;
            case GT4_AI_LET_LAPPED_BY:
                snprintf(text, sizeof text, "car %d: LET LAPPED BY car %d", c->id, c->behind_id);
                lab_act_add(g, text);
                break;
            default:
                break;
            }
        }
        g->lab_ai_prev_decision[i] = c->decision;
        g->lab_ai_prev_target[i] = c->ahead_id;
    }
}

/* --ai-lab's 2026 log chrome: chamfered panels, accent header, telemetry rows
   and a decision trace. Every string is measured and shrunk to fit the row. */
static void lab_accent(const race_game *g, int alpha, uint8_t c[4])
{
    int d = g && g->lab_hero >= 0 ? g->lab_hero : g && g->ai_difficulty >= 0
                                                      ? g->ai_difficulty : 0;
    static const uint8_t rgb[5][3] = {{127, 140, 154}, {46, 196, 182}, {255, 183, 3},
                                      {251, 133, 0}, {230, 57, 70}};
    if (d < 0 || d > 4)
        d = 0;
    c[0] = rgb[d][0];
    c[1] = rgb[d][1];
    c[2] = rgb[d][2];
    c[3] = (uint8_t)alpha;
}

static void lab_chamfer(float x, float y, float w, float h, float r, const uint8_t c[4])
{
    plat_draw_quad(NULL, x + r, y, w - 2.f * r, h, 0, 0, 1, 1, c);
    plat_draw_quad(NULL, x, y + r, w, h - 2.f * r, 0, 0, 1, 1, c);
}

static void lab_chrome(race_game *g, int x, int y, int w, int h, const char *title)
{
    uint8_t acc[4], border[4];
    static const uint8_t fill[4] = {8, 10, 14, 200};
    lab_accent(g, 90, border);
    lab_accent(g, 255, acc);
    lab_chamfer((float)x, (float)y, (float)w, (float)h, 4.f, border);
    lab_chamfer((float)x + 1.f, (float)y + 1.f, (float)(w - 2), (float)(h - 2), 3.f, fill);
    {
        int cx = x + 8;
        int th = hud_font_height(HUD_FONT_11);
        int ty = y + (14 - th) / 2;
        uint8_t bar[4] = {acc[0], acc[1], acc[2], 200};
        uint8_t tc[4] = {235, 240, 245, 200};
        if (ty < y)
            ty = y;
        plat_draw_quad(NULL, (float)cx, (float)(y + 2), 3.f, 10.f, 0, 0, 1, 1, bar);
        hud_font_draw(HUD_FONT_11, x + 16, ty, title, 2, tc);
    }
    if (g->run) {
        int on = ((gt4_race_run_frames(g->run) / 15u) & 1u) == 0;
        const char *live = "LIVE";
        int lw = hud_font_width(HUD_FONT_9, live, 0);
        int lh = hud_font_height(HUD_FONT_9);
        int lx = x + w - 10 - lw;
        int ly = y + (14 - lh) / 2;
        uint8_t dot[4] = {acc[0], acc[1], acc[2], (uint8_t)(on ? 255 : 70)};
        uint8_t lc[4] = {acc[0], acc[1], acc[2], 210};
        if (ly < y)
            ly = y;
        plat_draw_quad(NULL, (float)(lx - 8), (float)(y + 5), 4.f, 4.f, 0, 0, 1, 1, dot);
        hud_font_draw(HUD_FONT_9, lx, ly, live, 0, lc);
    }
    {
        uint8_t rule[4] = {255, 255, 255, 25};
        plat_draw_quad(NULL, (float)x + 8.f, (float)(y + 14), (float)(w - 16), 1.f, 0, 0, 1, 1,
                       rule);
    }
}

static int lab_decision_rgb(const char *word, uint8_t rgb[3])
{
    if (!strcmp(word, "OVERTAKE")) {
        rgb[0] = 40; rgb[1] = 230; rgb[2] = 80; return 1;
    }
    if (!strcmp(word, "ABORT")) {
        rgb[0] = 235; rgb[1] = 60; rgb[2] = 60; return 1;
    }
    if (!strcmp(word, "DEFEND")) {
        rgb[0] = 70; rgb[1] = 145; rgb[2] = 255; return 1;
    }
    if (!strcmp(word, "FOLLOW")) {
        rgb[0] = 245; rgb[1] = 220; rgb[2] = 55; return 1;
    }
    rgb[0] = 245; rgb[1] = 245; rgb[2] = 245;
    return 0;
}

static void draw_lab_calc(race_game *g, double dt)
{
    const gt4_ai_car *c;
    float mu, accel, v, brake_at, ttc, gap, closing, floor, side, lat, look, steer;
    char label[5][40], value[5][24];
    static const char *const unit[5] = {"m/s", "m", "s", "m", "rad"};
    int watch = watched_car(g);
    int x = 424, y = 52, w = 208;
    float widest = 0.f;
    (void)dt;
    if (!g || !g->ai_lab || !g->run || !g->hud || g->split || !g->lab_calc_on || g->lab_panel)
        return;
    if (watch < 0 || watch >= g_lab_aware.n)
        return;
    c = &g_lab_aware.car[watch];
    if (!c->present)
        return;
    accel = c->grip > .01f ? c->grip : 9.81f;
    mu = accel / 9.81f;
    v = c->radius > .1f ? sqrtf(mu * 9.81f * c->radius) : 0.f;
    brake_at = mu > .001f ? v * v / (2.f * mu * 9.81f) : 0.f;
    gap = c->gap;
    closing = c->closing;
    ttc = closing > .005f ? gap / closing : -1.f;
    floor = 1.2f + .15f * (float)g->lab_aggression;
    side = c->clear_r >= c->clear_l ? c->clear_r : c->clear_l;
    lat = fmaxf(0.f, side - floor);
    look = c->look_ahead > 1.f ? c->look_ahead : fminf(fmaxf(c->speed * 2.2f, 18.f), 90.f);
    steer = look > .01f ? atan2f(lat, look) : 0.f;
    snprintf(label[0], sizeof label[0], "V MU%.2f R%.0f", mu, c->radius);
    snprintf(value[0], sizeof value[0], "%.1f", v);
    snprintf(label[1], sizeof label[1], "BRAKE 2MUG%.1f", mu * 2.f * 9.81f);
    snprintf(value[1], sizeof value[1], "%.0f", brake_at);
    snprintf(label[2], sizeof label[2], "TTC GAP%.1f CL%.2f", gap, closing);
    if (ttc >= 0.f)
        snprintf(value[2], sizeof value[2], "%.0f", ttc);
    else
        snprintf(value[2], sizeof value[2], "inf");
    snprintf(label[3], sizeof label[3], "LAT CLR%.2f FLR%.2f", side, floor);
    snprintf(value[3], sizeof value[3], "%.2f", lat);
    snprintf(label[4], sizeof label[4], "STEER LOOK%.0f", look);
    snprintf(value[4], sizeof value[4], "%.2f", steer);
    lab_chrome(g, x, y, w, 74, "TELEMETRY");
    for (int i = 0; i < 5; i++) {
        int lw, vw, uw, row, ry = y + 14 + i * 12;
        int ly = ry + (12 - hud_font_height(HUD_FONT_9)) / 2;
        int vy = ry + (12 - hud_font_height(HUD_FONT_11)) / 2;
        uint8_t lc[4] = {150, 160, 175, 170};
        uint8_t vc[4] = {255, 255, 255, 255};
        uint8_t uc[4] = {150, 160, 175, 150};
        uint8_t sep[4] = {255, 255, 255, 25};
        if (ly < ry)
            ly = ry;
        if (vy < ry)
            vy = ry;
        lw = hud_font_width(HUD_FONT_9, label[i], 0);
        vw = hud_font_width(HUD_FONT_11, value[i], 0);
        uw = hud_font_width(HUD_FONT_9, unit[i], 0);
        hud_font_draw(HUD_FONT_9, x + 10, ly, label[i], 0, lc);
        {
            int ux = x + w - 10 - uw;
            int vx2 = ux - 4 - vw;
            hud_font_draw(HUD_FONT_11, vx2, vy, value[i], 0, vc);
            hud_font_draw(HUD_FONT_9, ux, ly, unit[i], 0, uc);
        }
        if (i < 4)
            plat_draw_quad(NULL, (float)(x + 10), (float)(ry + 12), (float)(w - 20), 1.f, 0, 0,
                           1, 1, sep);
        row = lw + 6 + vw + 4 + uw;
        if (row > widest)
            widest = row;
    }
    if (getenv("MOON_AI_LAB_TRACE")) {
        static unsigned lw_sec = ~0u;
        unsigned s = gt4_race_run_frames(g->run) / 60u;
        if (s != lw_sec) {
            lw_sec = s;
            fprintf(stderr, "ai log width: telemetry=%.0f limit=192\n", (double)widest);
        }
    }
}

static void lab_parse_act(const char *src, int *car, char *word, size_t wn, const char **detail)
{
    int id = -1, used = 0;
    *car = -1;
    if (sscanf(src, "car %d: %n", &id, &used) == 1 && used > 0) {
        *car = id;
        src += used;
    }
    if (!strncmp(src, "see car ", 8)) {
        snprintf(word, wn, "SEES");
        *detail = src;
        return;
    }
    {
        size_t i = 0;
        while (src[i] && src[i] != ' ' && src[i] != ':' && i + 1 < wn) {
            word[i] = src[i];
            i++;
        }
        word[i] = 0;
        while (src[i] == ' ' || src[i] == ':')
            i++;
        *detail = src + i;
    }
}

static void draw_lab_act(race_game *g, double dt)
{
    int x = 424, y = 132, w = 208;
    float widest = 0.f;
    static const float fade[4] = {1.f, .80f, .60f, .45f};
    (void)dt;
    if (!g || !g->ai_lab || !g->hud || g->split || !g->lab_act_on || g->lab_panel)
        return;
    lab_chrome(g, x, y, w, 88, "DECISION TRACE");
    {
    int shown = g->lab_act_n < 3 ? g->lab_act_n : 3;
    for (int k = 0; k < shown; k++) {
        int i = (g->lab_act_head - 1 - k + 5) % 5;
        int age = k;
        float a = fade[age < 4 ? age : 3];
        int car = -1, ry = y + 14 + k * 18, mid = ry + 9;
        char word[48], carlab[24];
        const char *detail;
        uint8_t acc[4], dcol[4], dc[4], gc[4], chip[4];
        int cw, ww, dw, row, word_size = HUD_FONT_11;
        int ty11 = ry + (18 - hud_font_height(HUD_FONT_9)) / 2;
        int tyw = ry + (18 - hud_font_height(HUD_FONT_11)) / 2;
        lab_parse_act(g->lab_act[i].text, &car, word, sizeof word, &detail);
        lab_accent(g, (int)(255.f * a), acc);
        lab_decision_rgb(word, dcol);
        dc[0] = dcol[0]; dc[1] = dcol[1]; dc[2] = dcol[2]; dc[3] = (uint8_t)(255.f * a);
        gc[0] = 160; gc[1] = 170; gc[2] = 185; gc[3] = (uint8_t)(255.f * a);
        chip[0] = dcol[0]; chip[1] = dcol[1]; chip[2] = dcol[2]; chip[3] = (uint8_t)(255.f * a);
        if (car >= 0)
            snprintf(carlab, sizeof carlab, "CAR %02d", car);
        else
            snprintf(carlab, sizeof carlab, "CAR --");
        if (ty11 < ry)
            ty11 = ry;
        if (tyw < ry)
            tyw = ry;
        cw = hud_font_width(HUD_FONT_9, carlab, 0);
        ww = hud_font_width(HUD_FONT_11, word, 0);
        dw = hud_font_width(HUD_FONT_9, detail, 0);
        row = 6 + 4 + cw + 5 + ww + 5 + dw;
        if (row > 192) {
            word_size = HUD_FONT_9;
            ww = hud_font_width(HUD_FONT_9, word, 0);
            tyw = ty11;
            row = 6 + 4 + cw + 5 + ww + 5 + dw;
        }
        plat_draw_quad(NULL, (float)(x + 10), (float)(mid - 3), 6.f, 6.f, 0, 0, 1, 1, chip);
        hud_font_draw(HUD_FONT_9, x + 20, ty11, carlab, 0, acc);
        hud_font_draw(word_size, x + 20 + cw + 5, tyw, word, 0, dc);
        hud_font_draw(HUD_FONT_9, x + 20 + cw + 5 + ww + 5, ty11, detail, 0, gc);
        if (k + 1 < shown) {
            uint8_t sep[4] = {255, 255, 255, 25};
            plat_draw_quad(NULL, (float)(x + 10), (float)(ry + 18), (float)(w - 20), 1.f, 0, 0,
                           1, 1, sep);
        }
        if (row > widest)
            widest = row;
    }
    }
    if (lab_see_line[0]) {
        uint8_t sc[4] = {150, 160, 175, 200};
        hud_font_draw(HUD_FONT_9, x + 10, y + 68, lab_see_line, 0, sc);
    }
    if (getenv("MOON_AI_LAB_TRACE")) {
        static unsigned lw_sec = ~0u;
        unsigned s = g->run ? gt4_race_run_frames(g->run) / 60u : 0u;
        if (s != lw_sec) {
            lw_sec = s;
            fprintf(stderr, "ai log width: decision=%.0f limit=192\n", (double)widest);
        }
    }
}

static void intent_colour(int decision, uint8_t c[4])
{
    switch (decision) {
    case GT4_AI_OVERTAKE:
        c[0] = 40; c[1] = 230; c[2] = 80; break; /* green */
    case GT4_AI_ABORT:
        c[0] = 235; c[1] = 60; c[2] = 60; break; /* red */
    case GT4_AI_DEFEND:
        c[0] = 70; c[1] = 145; c[2] = 255; break; /* blue */
    case GT4_AI_FOLLOW:
        c[0] = 245; c[1] = 220; c[2] = 55; break; /* yellow */
    case GT4_AI_LET_LAPPED_BY:
        c[0] = 150; c[1] = 150; c[2] = 150; break; /* grey */
    default:
        c[0] = 245; c[1] = 245; c[2] = 245; break; /* cruise */
    }
    c[3] = 255;
}

static int path_nearest(const gt4_assist_line *line, float x, float z)
{
    int best = 0;
    float bd = 1e30f;
    for (int i = 0; i < line->count; i++) {
        float dx = line->points[i][0] - x, dz = line->points[i][2] - z;
        float d = dx * dx + dz * dz;
        if (d < bd) {
            bd = d;
            best = i;
        }
    }
    return best;
}

/* Walk the real assist line from `start` for max_m metres. `off` shifts every
   sample sideways in the line's tangent frame. Returns projected screen
   points, the driven length and the summed heading change. */
static float path_seg_dist(const gt4_assist_line *line, int i, int j, float course_len)
{
    float a = line->distance[i], b = line->distance[j];
    if (j == 0 && b < a && course_len > 1.f)
        return (course_len - a) + b;
    return b >= a ? b - a : 0.f;
}

/* The anchor at an exact along-course distance, interpolated between the
   two surrounding samples. start_idx is the next sample to walk from. */
static int path_anchor_distance(const gt4_assist_line *line, float target, float course_len,
                                int *start_idx, float out[3], float *rx, float *rz)
{
    int count = line->count;
    if (!line || count < 2)
        return 0;
    for (int i = 0; i < count - 1; i++) {
        float d0 = line->distance[i], d1 = line->distance[i + 1];
        if (target >= d0 && target <= d1 && d1 - d0 > .0001f) {
            float t = (target - d0) / (d1 - d0);
            int j = i + 1;
            out[0] = line->points[i][0] + (line->points[j][0] - line->points[i][0]) * t;
            out[1] = line->points[i][1] + (line->points[j][1] - line->points[i][1]) * t;
            out[2] = line->points[i][2] + (line->points[j][2] - line->points[i][2]) * t;
            {
                float tx = line->points[j][0] - line->points[i][0];
                float tz = line->points[j][2] - line->points[i][2];
                float tl = sqrtf(tx * tx + tz * tz);
                if (tl > .0001f) {
                    tx /= tl;
                    tz /= tl;
                } else {
                    tx = 1.f;
                    tz = 0.f;
                }
                *rx = tz;
                *rz = -tx;
            }
            *start_idx = j;
            return 1;
        }
    }
    {
        int i = count - 1, j = 0;
        float d0 = line->distance[i], d1 = line->distance[j] + course_len;
        float tt = target < d0 ? target + course_len : target;
        if (d1 > d0 && tt >= d0 && tt <= d1) {
            float t = (tt - d0) / (d1 - d0);
            out[0] = line->points[i][0] + (line->points[j][0] - line->points[i][0]) * t;
            out[1] = line->points[i][1] + (line->points[j][1] - line->points[i][1]) * t;
            out[2] = line->points[i][2] + (line->points[j][2] - line->points[i][2]) * t;
            {
                float tx = line->points[j][0] - line->points[i][0];
                float tz = line->points[j][2] - line->points[i][2];
                float tl = sqrtf(tx * tx + tz * tz);
                if (tl > .0001f) {
                    tx /= tl;
                    tz /= tl;
                } else {
                    tx = 1.f;
                    tz = 0.f;
                }
                *rx = tz;
                *rz = -tx;
            }
            *start_idx = 0;
            return 1;
        }
    }
    return 0;
}

/* Walk the real assist line in ascending distance for max_m metres, emitting
   every sample. `off` shifts each sample sideways in the line's tangent
   frame. Returns projected screen points, length and heading change. */
static int path_build(const race_view *view, const gt4_assist_line *line, int start, float off,
                      float max_m, float course_len, float (*pts)[2], int cap, float *len_out,
                      float *curve_out)
{
    int count = line->count, i = start, n = 0;
    float acc = 0.f, curve = 0.f, prev_h = 0.f, length = 0.f;
    float lwx = 0.f, lwz = 0.f;
    int have_prev = 0;
    if (!line || count < 2 || cap < 2)
        return 0;
    while (n < cap && acc < max_m) {
        int j = (i + 1) % count;
        float dx = line->points[j][0] - line->points[i][0];
        float dz = line->points[j][2] - line->points[i][2];
        float dl = sqrtf(dx * dx + dz * dz);
        if (dl > .0001f) {
            float tx = dx / dl, tz = dz / dl;
            float nx = tz, nz = -tx; /* right of the line */
            float wx = line->points[i][0] + nx * off;
            float wz = line->points[i][2] + nz * off;
            float wy = line->points[i][1] + .4f, px, py, dep;
            if (race_view_world_to_screen(view, (float[3]){wx, wy, wz}, &px, &py, &dep)) {
                pts[n][0] = px;
                pts[n][1] = py;
                if (have_prev) {
                    float ddx = wx - lwx, ddz = wz - lwz;
                    length += sqrtf(ddx * ddx + ddz * ddz);
                }
                {
                    float h = atan2f(tx, tz);
                    if (have_prev)
                        curve += fabsf(remainderf(h - prev_h, 6.2831853f));
                    prev_h = h;
                }
                lwx = wx;
                lwz = wz;
                have_prev = 1;
                n++;
            }
        }
        acc += path_seg_dist(line, i, j, course_len);
        i = j;
    }
    if (len_out)
        *len_out = length;
    if (curve_out)
        *curve_out = curve;
    return n;
}

#ifndef __SWITCH__
static void draw_intent_trails(race_game *g, double dt)
{
    enum { PATH_POINTS = 96, NORMAL_POINTS = 64 };
    static const gt4_race_run *path_run;
    static float path_off[MOON_MAX_CARS];
    static int path_off_ok[MOON_MAX_CARS];
    static unsigned path_draw_sec = ~0u, path_vp_sec = ~0u;
    static int path_last_sec[MOON_MAX_CARS];
    static const char *const dec_name[6] = {"CRUISE", "FOLLOW", "OVERTAKE",
                                            "DEFEND", "ABORT", "LET LAPPED BY"};
    const gt4_assist_line *line;
    unsigned sec;
    float smooth = dt > 0.0 ? (float)fmin(1.0, dt / 0.25) : 1.f / 15.f;
    if (!g || !g->run || !g->view || g->ai_lab_view != AI_LAB_TOP_VIEW)
        return;
    line = race_view_assist_line(g->view);
    if (getenv("MOON_AI_LAB_TRACE")) {
        static unsigned gate_sec = ~0u;
        unsigned gs = gt4_race_run_frames(g->run) / 60u;
        if (gs != gate_sec) {
            gate_sec = gs;
            fprintf(stderr,
                    "ai path gate: view_line=%p count=%d aware_n=%d run=%p top=%d\n",
                    (const void *)line, line ? line->count : 0, g_lab_aware.n, (void *)g->run,
                    g->ai_lab_view == AI_LAB_TOP_VIEW);
        }
    }
    if (!line || line->count < 2)
        return;
    sec = gt4_race_run_frames(g->run) / 60u;
    if (path_run != g->run) {
        path_run = g->run;
        for (int i = 0; i < MOON_MAX_CARS; i++) {
            path_off_ok[i] = 0;
            path_off[i] = 0.f;
            path_last_sec[i] = -1;
        }
        path_draw_sec = ~0u;
        path_vp_sec = ~0u;
    }
    if (getenv("MOON_AI_LAB_TRACE") && sec != path_vp_sec) {
        path_vp_sec = sec;
        fprintf(stderr, "ai path vp: scene=%dx%d hud=640x448\n", g->ai_scene_w, g->ai_scene_h);
    }
    {
        int watch = g->ai_lab_watch;
        int watched_drawn = 0;
        float course_len = gt4_race_run_course_length(g->run);
        if (!(course_len > 1.f))
            course_len = line->distance[line->count - 1];
        for (int i = 0; i < g_lab_aware.n; i++) {
            const gt4_ai_car *c = &g_lab_aware.car[i];
            int id = c->id, start_idx, a, b;
            float p0_d, last_d, t0x, t0z, t1x, t1z, turn, target, off, curve = 0.f, len = 0.f;
            float cmd = 0.f, clear_side = 0.f, cap = 1.2f;
            float pts[PATH_POINTS][2], npts[NORMAL_POINTS][2];
            float anchor[3], arx = 1.f, arz = 0.f;
            float asx = 0.f, asy = 0.f, ansx = 0.f, ansy = 0.f;
            float csx = 0.f, csy = 0.f;
            int np, nn, aok = 0, ansok = 0, cok = 0;
            uint8_t col[4];
            if (!c->present || id < 0 || id >= MOON_MAX_CARS || id != watch)
                continue;
            {
                float target_d = c->dist + 1.2f;
                while (target_d >= course_len)
                    target_d -= course_len;
                if (!path_anchor_distance(line, target_d, course_len, &start_idx, anchor, &arx, &arz))
                    continue;
                p0_d = target_d;
            }
            intent_colour(c->decision, col);
            (void)off;
            np = path_build(g->view, line, start_idx, 0.f, 45.f, course_len, pts,
                            PATH_POINTS - 1, &len, &curve);
            nn = path_build(g->view, line, start_idx, 0.f, 30.f, course_len, npts,
                            NORMAL_POINTS - 1, NULL, NULL);
            {
                float ax = anchor[0] + arx * off;
                float az = anchor[2] + arz * off;
                float dep;
                aok = race_view_world_to_screen(g->view, (float[3]){ax, anchor[1] + .4f, az},
                                                &asx, &asy, &dep);
                ansok = race_view_world_to_screen(
                    g->view, (float[3]){anchor[0], anchor[1] + .4f, anchor[2]}, &ansx, &ansy, &dep);
                cok = race_view_world_to_screen(g->view,
                                                (float[3]){c->x, c->y + .4f, c->z}, &csx, &csy,
                                                &dep);
            }
            if (aok) {
                if (np > 0)
                    memmove(&pts[1], &pts[0], (size_t)np * sizeof pts[0]);
                pts[0][0] = asx;
                pts[0][1] = asy;
                np++;
            }
            if (ansok) {
                if (nn > 0)
                    memmove(&npts[1], &npts[0], (size_t)nn * sizeof npts[0]);
                npts[0][0] = ansx;
                npts[0][1] = ansy;
                nn++;
            }
            last_d = p0_d + len;
            if (nn >= 2) {
                uint8_t white[4] = {255, 255, 255, 90};
                plat_draw_band((const float (*)[2])npts, nn, 4.f, 2.f, white);
            }
            if (np >= 2) {
                uint8_t band[4] = {col[0], col[1], col[2], 150};
                if (cok) {
                    float conn[2][2] = {{csx, csy}, {pts[0][0], pts[0][1]}};
                    uint8_t cc[4] = {col[0], col[1], col[2], 150};
                    plat_draw_band((const float (*)[2])conn, 2, 2.f, 2.f, cc);
                }
                plat_draw_band((const float (*)[2])pts, np, 12.f, 7.f, band);
                if (cok && getenv("MOON_AI_LAB_TRACE")) {
                    unsigned frame = gt4_race_run_frames(g->run);
                    if (frame >= 1020u && frame <= 1200u) {
                        static unsigned carproj_sec = ~0u;
                        uint8_t mag[4] = {255, 0, 255, 255};
                        plat_draw_quad(NULL, csx - 3.f, csy - 3.f, 6.f, 6.f, 0, 0, 1, 1, mag);
                        if (carproj_sec != sec) {
                            carproj_sec = sec;
                            fprintf(stderr, "ai path car-proj: x=%.1f y=%.1f\n", csx, csy);
                        }
                    }
                }
                if (id == watch)
                    watched_drawn = 1;
                if (getenv("MOON_AI_LAB_TRACE") && (int)sec != path_last_sec[id]) {
                    path_last_sec[id] = (int)sec;
                    fprintf(stderr,
                            "ai path dist: car=%d car_d=%.1f p0_d=%.1f p_last_d=%.1f n=%d\n", id,
                            (double)c->dist, (double)p0_d, (double)last_d, np);
                    fprintf(stderr, "ai path colour: car=%d dec=%s len=%.1f\n", id,
                            dec_name[c->decision >= 0 && c->decision < 6 ? c->decision : 0],
                            (double)len);
                    fprintf(stderr,
                            "ai path: car=%d dec=%s off=%.1f m pts=%d len=%.1f curve=%.2f\n", id,
                            dec_name[c->decision >= 0 && c->decision < 6 ? c->decision : 0], off,
                            np, len, curve);
                }
            }
        }
        if (getenv("MOON_AI_LAB_TRACE") && sec != path_draw_sec && watched_drawn) {
            path_draw_sec = sec;
            fprintf(stderr, "ai path draw: watched=1 plus_ahead=0\n");
        }
    }
}
#endif

static float lab_profile_ceil(uint32_t car)
{
    uint32_t sess, prof;
    int player;
    if (!car)
        return 0.f;
    sess = GT4_U32(car + CAR_SESSION);
    if (!sess)
        return 0.f;
    player = (int)GT4_U8(car + CAR_PLAYER);
    prof = GT4_U32(sess + 0x10024u + (uint32_t)player * 4u);
    return prof ? GT4_F32(prof + 0x6c) : 0.f;
}

static float lab_mode_t(const race_game *g, int id)
{
    static const float tmode[5] = {0.f, .75f, .85f, .95f, .85f};
    int all = race_game_ai_lab_all();
    int mode = all >= 0 ? all : (id == 0 && g->lab_hero >= 0 ? g->lab_hero : g->ai_difficulty);
    return mode >= 0 && mode <= 4 ? tmode[mode] : 0.f;
}

/* Lab pace estimate and pass planner. Pace is a projected lap from each
   car's own progress, or the rolling real lap times once they exist. */
static void lab_ai_plans(race_game *g)
{
    static const gt4_race_run *plan_run;
    static float prev_prog[MOON_MAX_CARS], inst[MOON_MAX_CARS], pace_avg[MOON_MAX_CARS];
    static float prog4[MOON_MAX_CARS][4], derived_speed[MOON_MAX_CARS];
    static int prog4_i[MOON_MAX_CARS], prog4_n[MOON_MAX_CARS];
    static float last_lap[MOON_MAX_CARS], lap3[MOON_MAX_CARS][3];
    static int l3n[MOON_MAX_CARS], last_lap_no[MOON_MAX_CARS];
    static unsigned lap_frame[MOON_MAX_CARS];
    static int plan_active[MOON_MAX_CARS], plan_target[MOON_MAX_CARS];
    static int plan_corners[MOON_MAX_CARS], plan_start_pos[MOON_MAX_CARS];
    static int plan_last_section[MOON_MAX_CARS];
    static unsigned plan_expiry[MOON_MAX_CARS];
    static unsigned plan_cooldown[MOON_MAX_CARS];
    static int intent_active[MOON_MAX_CARS], intent_rival[MOON_MAX_CARS];
    static int intent_start_line[MOON_MAX_CARS], intent_moved[MOON_MAX_CARS];
    static int intent_last_why[MOON_MAX_CARS];
    static int see_target[MOON_MAX_CARS], see_n[MOON_MAX_CARS];
    static float see_gap[MOON_MAX_CARS], see_closing[MOON_MAX_CARS], see_catch[MOON_MAX_CARS];
    static int defend_active[MOON_MAX_CARS], defend_threat[MOON_MAX_CARS];
    static int defend_lane[MOON_MAX_CARS], defend_base[MOON_MAX_CARS];
    static int defend_section[MOON_MAX_CARS], defend_state[MOON_MAX_CARS];
    static unsigned intent_until[MOON_MAX_CARS], intent_cooldown[MOON_MAX_CARS];
    static float intent_window[MOON_MAX_CARS];
    static float plan_base_ceil[MOON_MAX_CARS];
    static int plan_commit_logged[MOON_MAX_CARS];
    static unsigned pace_print_sec = ~0u;
    float course_len;
    unsigned frame, sec;
    if (!g || !g->run || !g->ai_lab || g_lab_aware.n <= 0)
        return;
    course_len = gt4_race_run_course_length(g->run);
    if (!(course_len > 1.f))
        return;
    frame = gt4_race_run_frames(g->run);
    sec = frame / 60u;
    if (plan_run != g->run) {
        plan_run = g->run;
        for (int i = 0; i < MOON_MAX_CARS; i++) {
            prev_prog[i] = -1.f;
            inst[i] = 0.f;
            pace_avg[i] = 0.f;
            prog4_i[i] = prog4_n[i] = 0;
            derived_speed[i] = 0.f;
            last_lap[i] = 0.f;
            lap3[i][0] = lap3[i][1] = lap3[i][2] = 0.f;
            l3n[i] = 0;
            last_lap_no[i] = -1;
            lap_frame[i] = 0;
            plan_active[i] = 0;
            plan_target[i] = -1;
            plan_corners[i] = 0;
            plan_start_pos[i] = 0;
            plan_last_section[i] = -1;
            plan_expiry[i] = 0;
            plan_cooldown[i] = 0;
            intent_active[i] = 0;
            intent_rival[i] = -1;
            intent_start_line[i] = -1;
            intent_moved[i] = 0;
            intent_last_why[i] = -1;
            see_target[i] = -1;
            see_n[i] = 0;
            see_gap[i] = see_closing[i] = see_catch[i] = 0.f;
            defend_active[i] = 0;
            defend_threat[i] = -1;
            defend_lane[i] = defend_base[i] = 6;
            defend_section[i] = -1;
            defend_state[i] = 0;
            intent_until[i] = 0;
            intent_cooldown[i] = 0;
            intent_window[i] = 0.f;
            plan_base_ceil[i] = 0.f;
            plan_commit_logged[i] = 0;
            lab_pass_hold[i] = 0;
        }
        pace_print_sec = ~0u;
    }
    for (int i = 0; i < g_lab_aware.n; i++) {
        const gt4_ai_car *c = &g_lab_aware.car[i];
        uint32_t car;
        int id = c->id, lap, sec_now;
        float dprog, speed, proj, avg, disp;
        if (!c->present || id < 0 || id >= MOON_MAX_CARS)
            continue;
        car = c->car;
        dprog = prev_prog[id] >= 0.f ? c->progress - prev_prog[id] : 0.f;
        prev_prog[id] = c->progress;
        prog4_i[id] = (prog4_i[id] + 1) % 4;
        prog4[id][prog4_i[id]] = c->progress;
        if (prog4_n[id] < 4)
            prog4_n[id]++;
        {
            int old_i = (prog4_i[id] + 1) % 4;
            float dmps = prog4_n[id] >= 4
                             ? (c->progress - prog4[id][old_i]) / (4.f / 60.f)
                             : dprog * 60.f;
            if (dmps > .5f)
                derived_speed[id] = dmps;
        }
        if (getenv("MOON_AI_LAB_TRACE") && sec != pace_print_sec) {
            if (id < 3 && car) {
                float vx = GT4_F32(car + CAR_VELOCITY), vy = GT4_F32(car + CAR_VELOCITY + 4);
                fprintf(stderr,
                        "ai speed: car=%d field=0x%x raw=%.2f mps=%.2f abs=%.2f vel=%.2f\n", id,
                        (unsigned)(car + CAR_SPEED), (double)GT4_F32(car + CAR_SPEED),
                        (double)derived_speed[id], (double)GT4_F32(car + CAR_ABS_SPEED),
                        (double)sqrtf(vx * vx + vy * vy));
            }
            fprintf(stderr, "ai gap: car=%d ahead=%d gap=%.1f closing=%.2f\n", id, c->ahead_id,
                    (double)c->gap, (double)c->closing);
        }
        if (dprog > 0.f) {
            speed = dprog * 60.f;
            proj = course_len / speed;
            if (inst[id] <= 0.f)
                inst[id] = proj;
            else
                inst[id] += (proj - inst[id]) * .1f;
        }
        lap = car ? (int)(int16_t)GT4_U16(car + CAR_POSITION + CAR_BLOCK_LAP_COUNT) : 0;
        if (lap != last_lap_no[id]) {
            if (frame > lap_frame[id]) {
                float t = (float)(frame - lap_frame[id]) / 60.f;
                if (t > 1.f) {
                    last_lap[id] = t;
                    if (getenv("MOON_AI_LAB_TRACE"))
                        fprintf(stderr, "ai lap: car=%d lap=%d time=%.2f\n", id, lap,
                                (double)t);
                    lap3[id][0] = lap3[id][1];
                    lap3[id][1] = lap3[id][2];
                    lap3[id][2] = t;
                    if (l3n[id] < 3)
                        l3n[id]++;
                }
            }
            lap_frame[id] = frame;
            last_lap_no[id] = lap;
        }
        disp = last_lap[id] > 0.f ? last_lap[id] : inst[id];
        avg = inst[id];
        if (l3n[id] > 0) {
            avg = 0.f;
            for (int k = 0; k < l3n[id]; k++)
                avg += lap3[id][k];
            avg /= (float)l3n[id];
        }
        pace_avg[id] = avg;
        if (getenv("MOON_AI_LAB_TRACE") && sec != pace_print_sec) {
            fprintf(stderr, "ai pace: car=%d lap=%.2f avg3=%.2f\n", id, (double)disp,
                    (double)avg);
        }
        if (g->ai_difficulty != 0 || race_game_ai_lab_all() >= 0) {
            int best = -1, behind = -1, n = 0;
            float best_catch = 1e9f, best_gap = 0.f, best_closing = 0.f;
            float behind_catch = 1e9f, behind_gap = 0.f;
            for (int j = 0; j < g_lab_aware.n; j++) {
                const gt4_ai_car *o = &g_lab_aware.car[j];
                float dp, gap, closing, ct;
                if (j == i || !o->present)
                    continue;
                dp = o->progress - c->progress;
                gap = fabsf(dp);
                if (gap > 80.f)
                    continue;
                n++;
                if (dp > 0.f) {
                    closing = derived_speed[id] - derived_speed[j];
                    if (closing > .1f) {
                        ct = gap / closing;
                        if (ct < best_catch) {
                            best_catch = ct;
                            best = j;
                            best_gap = gap;
                            best_closing = closing;
                        }
                    }
                } else {
                    closing = derived_speed[j] - derived_speed[id];
                    if (closing > .1f) {
                        ct = gap / closing;
                        if (ct < behind_catch) {
                            behind_catch = ct;
                            behind = j;
                            behind_gap = gap;
                        }
                    }
                }
            }
            if (getenv("MOON_AI_LAB_TRACE") && sec != pace_print_sec) {
                fprintf(stderr,
                        "ai see: car=%d n=%d first=%d gap=%.1f closing=%.2f catch=%.1fs\n", id, n,
                        best, (double)best_gap, (double)best_closing, (double)best_catch);
            }
            if (best != see_target[id] && getenv("MOON_AI_LAB_TRACE")) {
                fprintf(stderr, "ai see target: car=%d from=%d to=%d why=%s\n", id,
                        see_target[id], best,
                        best < 0 ? "lost" : see_target[id] < 0 ? "new" : "catch");
            }
            see_target[id] = best;
            see_n[id] = n;
            see_gap[id] = best_gap;
            see_closing[id] = best_closing;
            see_catch[id] = best_catch;
            if (id == g->ai_lab_watch) {
                if (best >= 0)
                    snprintf(lab_see_line, sizeof lab_see_line, "SEE n=%d first=%d gap=%.0f catch=%.1fs",
                             n, best, (double)best_gap, (double)best_catch);
                else
                    snprintf(lab_see_line, sizeof lab_see_line, "SEE n=%d first=-", n);
            }
            if (race_game_ai_lab_defend()) {
                uint32_t obj = car ? car + CAR_FIELD_DRIVER_MODEL : 0;
                int kind = obj ? (int)GT4_U8(obj + 0x1f) : 0;
                int cur = obj ? (int)GT4_U8(obj + 0x1c) : 6;
                int section = obj ? (int)GT4_U8(obj + 0x1d) : -1;
                int inside = kind == 1 ? 1 : kind == 2 ? 2 : (cur == 1 ? 1 : 2);
                int state = 0;
                if (defend_active[id]) {
                    if (g_lab_aware.contact || behind < 0 || behind != defend_threat[id] ||
                        behind_catch > 2.5f || section != defend_section[id]) {
                        gt4_race_run_ai_defend_release(g->run, id, defend_base[id]);
                        state = 3;
                        defend_active[id] = 0;
                    } else if (behind_catch < 1.5f) {
                        if (obj && GT4_U16(obj + 0x18) == 0)
                            gt4_race_run_ai_defend(g->run, id, defend_lane[id]);
                        state = 2;
                    } else {
                        state = 2;
                    }
                } else if (behind >= 0 && behind_catch < 1.2f && cur != inside) {
                    defend_active[id] = 1;
                    defend_threat[id] = behind;
                    defend_lane[id] = inside;
                    defend_base[id] = cur;
                    defend_section[id] = section;
                    gt4_race_run_ai_defend(g->run, id, inside);
                    state = 1;
                }
                if (state && state != defend_state[id] && getenv("MOON_AI_LAB_TRACE")) {
                    fprintf(stderr,
                            "ai defend: car=%d threat=%d catch=%.2fs lane=%d state=%s\n", id,
                            behind, (double)behind_catch,
                            state == 3 ? defend_base[id] : defend_lane[id],
                            state == 1 ? "cover" : state == 3 ? "release" : "hold");
                    defend_state[id] = state;
                } else if (!state) {
                    defend_state[id] = 0;
                }
            }
        }

        /* Planner runs twice a second, and every frame while a plan lives. */
        sec_now = car ? (int)GT4_U8(car + CAR_FIELD_DRIVER_MODEL + 0x1d) : 0;
        if (frame % 30u == 0u || plan_active[id]) {
            int target = c->ahead_id;
            float delta = 0.f, gap = c->gap;
            int pos = car ? (int)GT4_U8(car + CAR_FIELD_POSITION) : 0;
            if (plan_active[id]) {
                int abort = 0, pass_abort = 0;
                const char *why = NULL;
                uint32_t obj = car ? car + CAR_FIELD_DRIVER_MODEL : 0;
                if (!plan_commit_logged[id] && obj && GT4_U16(obj + 0x18) > 0) {
                    float tm = lab_mode_t(g, id), w;
                    plan_commit_logged[id] = 1;
                    w = derived_speed[id] * tm;
                    if (w < 8.f)
                        w = 8.f;
                    else if (w > 60.f)
                        w = 60.f;
                    fprintf(stderr, "ai plan commit: car=%d target=%d t=%.1f\n", id,
                            plan_target[id], (double)frame / 60.0);
                    fprintf(stderr,
                            "ai pass: car=%d rival=%d gap=%.1f v=%.1f window=%.1f t=%.2f\n",
                            id, plan_target[id], (double)c->gap, (double)derived_speed[id],
                            (double)w, (double)tm);
                }
                {
                    float tm = lab_mode_t(g, id), w = derived_speed[id] * tm;
                    if (w < 8.f)
                        w = 8.f;
                    else if (w > 60.f)
                        w = 60.f;
                    if (intent_active[id]) {
                        uint32_t iobj = car ? car + CAR_FIELD_DRIVER_MODEL : 0;
                        int line = iobj ? (int)GT4_U8(iobj + 0x1c) : -1;
                        int why = 0;
                        const char *wn = "open";
                        if (line != intent_start_line[id])
                            intent_moved[id] = 1;
                        if (intent_moved[id]) {
                            why = 1;
                            wn = "moved";
                        } else if (iobj && GT4_U16(iobj + 0x18) > 0) {
                            why = 2;
                            wn = "already_followed";
                        } else if (line == 4) {
                            why = 3;
                            wn = "line4";
                        } else if (line == 3) {
                            why = 4;
                            wn = "line3";
                        } else if (iobj && GT4_F32(iobj + 0x2c) > 0.f) {
                            why = 5;
                            wn = "blending";
                        } else if (iobj && (GT4_U8(iobj + 0x43) == 1 || GT4_U8(iobj + 0x43) == 2 ||
                                            GT4_U8(iobj + 0x43) == 5)) {
                            why = 6;
                            wn = "corner";
                        } else if (line == 6) {
                            why = 7;
                            wn = "middle";
                        }
                        if (getenv("MOON_AI_LAB_TRACE") && why != intent_last_why[id]) {
                            intent_last_why[id] = why;
                            fprintf(stderr, "ai lane: car=%d rival=%d moved=%d why=%s\n", id,
                                    intent_rival[id], intent_moved[id], wn);
                        }
                        if (g_lab_aware.contact) {
                            fprintf(stderr,
                                    "ai intent: car=%d rival=%d gap=%.1f window=%.1f state=abort\n",
                                    id, intent_rival[id], (double)c->gap,
                                    (double)intent_window[id]);
                            gt4_race_run_ai_intent_clear(g->run, id);
                            gt4_ai_abort_pass(car);
                            intent_active[id] = 0;
                            intent_cooldown[id] = frame + 360u;
                            plan_cooldown[id] = frame + 360u;
                        } else if (target != intent_rival[id] || gap > intent_window[id] * 1.6f ||
                                   frame > intent_until[id] ||
                                   (pos > 0 && pos != plan_start_pos[id])) {
                            fprintf(stderr,
                                    "ai intent: car=%d rival=%d gap=%.1f window=%.1f state=clear\n",
                                    id, intent_rival[id], (double)c->gap,
                                    (double)intent_window[id]);
                            gt4_race_run_ai_intent_clear(g->run, id);
                            intent_active[id] = 0;
                            intent_cooldown[id] = frame + 360u;
                        }
                    } else if ((race_game_ai_lab_all() >= 0 ||
                                (g->ai_difficulty != 0 && id != 0)) &&
                               id < gt4_race_run_cars(g->run) &&
                               c->decision == GT4_AI_OVERTAKE && c->closing > 0.f &&
                               target >= 0 && target < g_lab_aware.n) {
                        float catch_t = c->closing > .1f ? gap / c->closing : 99.f;
                        float floor_clear = 1.2f + .15f * (float)g->lab_aggression;
                        float side_clear = fmaxf(c->clear_l, c->clear_r);
                        const char *why = NULL;
                        if (frame < intent_cooldown[id] || frame < lab_pass_hold[id])
                            why = "cooldown";
                        else if (catch_t >= 2.5f)
                            why = "pace";
                        else if (side_clear < floor_clear + 1.5f)
                            why = "room";
                        else if (gap >= w)
                            why = "window";
                        if (why) {
                            static const char *last[MOON_MAX_CARS];
                            if (last[id] != why) {
                                last[id] = why;
                                fprintf(stderr, "ai hold: car=%d why=%s\n", id, why);
                            }
                        } else {
                            uint32_t tc = g_lab_aware.car[target].car;
                            int rival_player = tc ? (int)GT4_U8(tc + CAR_PLAYER) : 0;
                            gt4_race_run_ai_intent(g->run, id, rival_player);
                            intent_active[id] = 1;
                            intent_rival[id] = target;
                            intent_start_line[id] = car ? (int)GT4_U8(car + CAR_FIELD_DRIVER_MODEL + 0x1c) : -1;
                            intent_moved[id] = 0;
                            intent_last_why[id] = -1;
                            intent_until[id] = frame + 240u;
                            intent_window[id] = w;
                            fprintf(stderr,
                                    "ai intent: car=%d rival=%d gap=%.1f window=%.1f state=set\n",
                                    id, rival_player, (double)gap, (double)w);
                        }
                    }
                }
                if (g_lab_aware.contact && plan_commit_logged[id]) {
                    abort = 1;
                    pass_abort = 1;
                    why = "contact";
                } else if (pos > 0 && pos != plan_start_pos[id]) {
                    abort = 1;
                } else if (gap > 60.f) {
                    abort = 1;
                } else if (frame > plan_expiry[id]) {
                    abort = 1;
                } else if (target != plan_target[id]) {
                    abort = 1;
                } else if (sec_now != plan_last_section[id]) {
                    plan_last_section[id] = sec_now;
                    if (--plan_corners[id] <= 0)
                        abort = 1;
                }
                if (abort) {
                    uint32_t tc = plan_target[id] >= 0 && plan_target[id] < g_lab_aware.n
                                      ? g_lab_aware.car[plan_target[id]].car
                                      : 0;
                    if (intent_active[id]) {
                        fprintf(stderr,
                                "ai intent: car=%d rival=%d gap=%.1f window=%.1f state=%s\n", id,
                                intent_rival[id], (double)c->gap, (double)intent_window[id],
                                why ? "abort" : "clear");
                        gt4_race_run_ai_intent_clear(g->run, id);
                        intent_active[id] = 0;
                        intent_cooldown[id] = frame + 30u;
                    }
                    float cur = lab_profile_ceil(tc);
                    if (why)
                        fprintf(stderr, "ai plan abort: car=%d reason=%s\n", id, why);
                    if (pass_abort) {
                        fprintf(stderr, "ai pass abort: car=%d reason=contact t=%.1f\n", id,
                                (double)frame / 60.0);
                        gt4_ai_abort_pass(car);
                        plan_cooldown[id] = frame + 360u;
                    }
                    fprintf(stderr, "ai plan restore: car=%d ceil=%.3f (base=%.3f)\n",
                            plan_target[id], (double)cur, (double)plan_base_ceil[id]);
                    plan_active[id] = 0;
                } else if (target >= 0 && target < g_lab_aware.n) {
                    delta = avg - pace_avg[target];
                    gap = c->gap;
                }
            }
            if (!plan_active[id] && frame >= plan_cooldown[id] &&
                frame >= lab_pass_hold[id] && target >= 0 &&
                target < g_lab_aware.n) {
                delta = avg - pace_avg[target];
                if (delta < -.15f && gap < 40.f &&
                    (c->decision == GT4_AI_OVERTAKE || c->decision == GT4_AI_FOLLOW)) {
                    const char *side = c->clear_l > c->clear_r ? "left" : "right";
                    uint32_t tc = g_lab_aware.car[target].car;
                    plan_active[id] = 1;
                    plan_target[id] = target;
                    plan_corners[id] = 2;
                    plan_start_pos[id] = pos;
                    plan_last_section[id] = sec_now;
                    plan_expiry[id] = frame + 8u * 60u;
                    plan_base_ceil[id] = lab_profile_ceil(tc);
                    plan_commit_logged[id] = 0;
                    fprintf(stderr,
                            "ai plan: car=%d target=%d delta=%.2f gap=%.1f ceil=%.3f\n", id,
                            target, (double)delta, (double)gap, (double)plan_base_ceil[id]);
                }
            }
        }
    }
    if (sec != pace_print_sec)
        pace_print_sec = sec;
}

static void lab_lap_trace(race_game *g)
{
    static const gt4_race_run *run;
    static int last_lap[MOON_MAX_CARS];
    static unsigned lap0[MOON_MAX_CARS];
    unsigned f;
    int n;
    if (!g || !g->run)
        return;
    f = gt4_race_run_frames(g->run);
    n = gt4_race_run_cars(g->run);
    if (run != g->run) {
        run = g->run;
        for (int i = 0; i < MOON_MAX_CARS; i++) {
            last_lap[i] = -2;
            lap0[i] = 0;
        }
    }
    for (int i = 0; i < n && i < MOON_MAX_CARS; i++) {
        uint32_t c = gt4_race_run_car(g->run, i);
        int lap = (int)(int16_t)GT4_U16(c + CAR_POSITION + CAR_BLOCK_LAP_COUNT);
        if (last_lap[i] == -2) {
            last_lap[i] = lap;
            lap0[i] = f;
            continue;
        }
        if (lap != last_lap[i]) {
            float t = (float)(f - lap0[i]) / 60.f;
            if (t > 1.f && getenv("MOON_AI_LAB_TRACE"))
                fprintf(stderr, "ai lap: car=%d lap=%d time=%.2f\n", i, lap, (double)t);
            lap0[i] = f;
            last_lap[i] = lap;
        }
    }
}

/* Stage 1 evidence and the panel/log overlays. The lap limit was lifted in
   gt4_race_run_set_ai_lab_drive; this logs the configured count and the
   live lap count once a race second, proving the field passes it without a
   finish. It draws the menu and both logs. */
static void draw_ai_lab(race_game *g, double dt)
{
    if (!g || !g->ai_lab || !g->run)
        return;
    lab_lap_trace(g);
    if (g->lab_calc_on || g->lab_act_on || g->ai_lab_view == AI_LAB_TOP_VIEW) {
        if (g_lab_aware_run != g->run) {
            g_lab_aware_run = g->run;
            for (int i = 0; i < MOON_MAX_CARS; i++)
                g->lab_ai_prev_decision[i] = g->lab_ai_prev_target[i] = -1;
        }
        gt4_race_run_ai_aware(g->run, &g_lab_aware, g->lab_aggression);
        g->lab_contact_now = g_lab_aware.contact;
        if (g->lab_contact_now)
            g->lab_contact_frames++;
        if (g->lab_act_on)
            lab_act_from_aware(g);
        /* Behaviour lives in src/core/physics/ai_race_craft.c; the HUD only traces. */
        if (getenv("MOON_AI_LAB_TRACE")) {
            static const gt4_race_run *swap_run;
            static int swap_prev[MOON_MAX_CARS];
            int cars = gt4_race_run_cars(g->run);
            if (swap_run != g->run) {
                swap_run = g->run;
                for (int i = 0; i < MOON_MAX_CARS; i++)
                    swap_prev[i] = 0;
            }
            for (int i = 0; i < cars && i < MOON_MAX_CARS; i++) {
                uint32_t car = gt4_race_run_car(g->run, i);
                int pos = car ? (int)GT4_U8(car + CAR_FIELD_POSITION) : 0;
                if (pos > 0 && swap_prev[i] > 0 && pos != swap_prev[i]) {
                    fprintf(stderr, "ai lab swap: t=%.1f car=%d passed=%d from=%d to=%d\n",
                            (double)gt4_race_run_frames(g->run) / 60.0, i, pos < swap_prev[i],
                            swap_prev[i], pos);
                    if (pos < swap_prev[i]) {
                        lab_pass_hold[i] = gt4_race_run_frames(g->run) + 240u;
                        {
                            uint32_t sc = gt4_race_run_car(g->run, i);
                            if (sc)
                                gt4_ai_set_lab_commit_hold((int)GT4_U8(sc + CAR_PLAYER), 240);
                        }
                    }
                }
                if (pos > 0)
                    swap_prev[i] = pos;
            }
        }
    }
    {
        unsigned f = gt4_race_run_frames(g->run), second = f / 60u;
        if (second != g->lab_log_second) {
            g->lab_log_second = second;
            if (getenv("MOON_AI_LAB_TRACE")) {
                uint32_t cond = gt4_race_run_conductor(g->run);
                {
                    int vis = 0;
                    char ids[512] = {0};
                    int shown = gt4_race_run_cars(g->run) +
                                gt4_race_run_phantom_count(g->run);
                    for (int i = 0; i < shown; i++) {
                        float pp[3], rr[9], sx, sy, dep;
                        int ok = i < gt4_race_run_cars(g->run)
                                     ? gt4_race_run_pose(g->run, i, pp, rr, NULL)
                                     : gt4_race_run_phantom_pose(
                                           g->run, i - gt4_race_run_cars(g->run), pp, rr, NULL);
                        if (!ok || !race_view_world_to_screen(g->view, pp, &sx, &sy, &dep) ||
                            sx < 0.f || sx >= 640.f || sy < 0.f || sy >= 448.f)
                            continue;
                        vis++;
                        if (strlen(ids) < sizeof ids - 8)
                            snprintf(ids + strlen(ids), sizeof ids - strlen(ids), "%s%d",
                                     ids[0] ? "," : "", i);
                    }
                    fprintf(stderr, "ai lab screen: visible=%d cars=[%s] frame=%u\n", vis, ids,
                            f);
                }
                int cars = gt4_race_run_cars(g->run);
                int order[MOON_MAX_CARS];
                int n = cars < MOON_MAX_CARS ? cars : MOON_MAX_CARS;
                char laps[160] = {0}, ord[160] = {0};
                for (int i = 0; i < n; i++) {
                    uint32_t c = gt4_race_run_car(g->run, i);
                    char one[32];
                    snprintf(one, sizeof one, "%s%d", i ? "," : "",
                             (int)(int16_t)GT4_U16(c + CAR_POSITION + CAR_BLOCK_LAP_COUNT));
                    strncat(laps, one, sizeof laps - strlen(laps) - 1);
                    order[i] = (int)GT4_U8(cond + CONDUCTOR_FIELD_POSITION_ORDER_U +
                                           (uint32_t)i * 4);
                    snprintf(one, sizeof one, "%s%d", i ? "," : "", order[i]);
                    strncat(ord, one, sizeof ord - strlen(ord) - 1);
                }
                {
                    uint32_t race = GT4_U32(cond);
                    fprintf(stderr,
                            "ai lab lap: t=%.1fs official_laps=[%s] course_laps=%u "
                            "session_laps=%u player_finished=%.1f run_finished=%d order=[%s] "
                            "hero=%d field=%d pairs=%d contact=%d contact_frames=%d "
                            "act[cruise=%d follow=%d overtake=%d defend=%d abort=%d let=%d] "
                            "c0[dec=%d lat=%.2f app=%.2f]\n",
                            (double)f / 60.0, laps, gt4_race_run_original_laps(g->run),
                            race ? GT4_U32(race) : 0, g->finished,
                            gt4_race_run_finished(g->run), ord, ai_hero_request,
                            g->ai_difficulty, g_lab_aware.pairs, g->lab_contact_now,
                            g->lab_contact_frames, g->lab_act_count[0],
                            g->lab_act_count[1], g->lab_act_count[2], g->lab_act_count[3],
                            g->lab_act_count[4], g->lab_act_count[5],
                            g_lab_aware.n > 0 ? g_lab_aware.car[0].decision : -1, 0.f, 0.f);
                }
            }
        }
    }
    if (!g->hud)
        return;
#ifndef __SWITCH__
    draw_intent_trails(g, dt);
#endif
    draw_lab_panel(g);
    draw_lab_calc(g, dt);
    draw_lab_act(g, dt);
}


void race_game_draw_hud(race_game *g, double dt)
{
    gt4_race_hud r;
    race_hud_state s;
    if (!g || !g->ready || !g->run || !g->vol)
        return;
    {
        int sw = 0, sh = 0, sx = 0, sy = 0;
        plat_video_view_rect(&sw, &sh, &sx, &sy);
        g->ai_scene_w = sw;
        g->ai_scene_h = sh;
    }
    /* Original: func_0033F2E8 +0x458..0x49C: scene correction precedes HUD.
       ResultLicense supplies its own correction/saturation through screen;
       do not correct its capture twice. */
    int32_t license_state;
    uint32_t license_time;
    int license_failure = !g->replaying && g->finished >= 0 &&
                          race_game_license_result(g, &license_state, &license_time) &&
                          license_state <= 0;
    if (!license_failure) {
        int options[4];
        race_pause_display_options_for(g->replaying, options);
        screen_setting_draw(&g->screen_setting, options);
    }
    if (g->cinema.on && g->cinema.clean) {
        if (g->pause)
            draw_pause(g, dt);
        return;
    }
    if (g->split) {
        split_hud(g, dt);
        return;
    }
    g->pad = plat_pad_id(0) >= 0;
    if (getenv("MOON_RACE_SNAPSHOT"))
        return; /* tests: the captured scene alone */
    if (getenv("MOON_RACE_FILM"))
        return; /* P: clean filming frame */
    /* the replay: the display off as replay_display_enable's default
       (P: what it shows when on is not read) */
    if (!g->hud) {
        g->hud = race_hud_open(g->vol);
        race_hud_set_icon(g->hud, hud_icon, g);
    }
    if (!g->ai_lab) { /* the lab's HUD filter hides the music plate too */
        char title[96], artist[96];
        if (race_audio_music_title(g->audio, title, sizeof title, artist, sizeof artist)) {
            static char last[96];
            race_hud_music(g->hud, title, artist);
            if (getenv("MOON_SOUND_TRACE") && strcmp(last, title)) {
                fprintf(stderr, "race music title: %s / %s\n", title, artist);
                snprintf(last, sizeof last, "%s", title);
            }
        } else
            race_hud_music(g->hud, "", ""); /* no racing track yet in this race */
    }
    if (g->hud_course[0]) { /* the course's map and logo (the replay's opening shows the logo) */
        race_hud_set_course(g->hud, g->hud_course);
        g->hud_course[0] = 0;
    }
    /* 0039CDF0/0039EC40: a change of watched entry queues the replay name.
       Presentation alone reads the option word; the simulation is untouched. */
    if (g->hud && !g->ai_lab) {
        int watched = watched_car(g);
        race_hud_draw_car_name(g->hud, watched >= 0 && watched < 6 ? g->hud_names[watched] : "",
                               watched, g->replaying ? (g->rmode == 0 ? 4 : g->rmode == 1 ? 3 : 2) : 0,
                               menu_race_display_flags(NULL), g->car_cam, g->held ? 0 : (float)dt);
    }
    if (g->replaying && g->rmode != 2) { /* Normal and Dive: no display, the logo */
        race_hud_draw_replay(g->hud, NULL, 0, 1);
        race_hud_draw_music(g->hud, g->held ? 0.f : (float)dt);
        replay_opening(g);
        replay_overlay(g);
        plat_video_set_view(
            640, 448); /* the frame's 448 lines, as race_hud_draw leaves it: no black band below */
        return;
    }
    if (!g->hud) {
        g->hud = race_hud_open(g->vol);
        race_hud_set_icon(g->hud, hud_icon, g);
    }
    if (g->hud_course[0]) {
        race_hud_set_course(g->hud, g->hud_course);
        g->hud_course[0] = 0;
    }
    if (!gt4_race_run_hud(g->run, watched_car(g), &r))
        return;
    memset(&s, 0, sizeof s);
    s.display_hidden = ~menu_race_display_flags(NULL);
    s.rank = r.rank;
    /* With phantoms the guest's six-car order stops at P6; the live place
       comes from the merged classification, the same one results and the
       pre-race panel read. */
    if (gt4_race_run_phantom_count(g->run)) {
        gt4_race_entrant ents[MOON_MAX_CARS];
        int n = gt4_race_run_classification(g->run, ents, MOON_MAX_CARS);
        int watched = watched_car(g);
        for (int k = 0; k < n; k++)
            if (ents[k].id == watched) {
                s.rank = (int8_t)(k + 1);
                break;
            }
    }
    s.cars = gt4_race_run_cars(g->run);
    s.map_cars = gt4_race_run_field_size(g->run);
    if (getenv("MOON_HUD_RANK_TRACE"))
        fprintf(stderr, "hud rank: frame=%u watched=%d rank=%d cars=%d field=%d\n",
                race_game_frames(g), watched_car(g), (int)s.rank, s.cars, s.map_cars);
    s.lap = r.lap;
    s.laps = r.laps;
    s.lap_time = r.lap_time;
    s.best_lap = r.best_lap;
    s.last_lap = r.last_lap;
    s.speed = r.speed;
    s.rpm = r.rpm;
    s.gear = r.gear;
    s.suggested_gear = r.suggested_gear;
    s.suggested_gear_flash = r.suggested_gear_flash;
    s.throttle = r.throttle;
    s.brake = r.brake;
    s.replay = g->replaying;
    s.side_g = r.side_g;
    { /* 0039E7CC..0039E818: presentation reads 00344680, angle multiplied by -90. */
        uint32_t car = gt4_race_run_car(g->run, watched_car(g));
        s.steering = GT4_F32(car + CAR_HUD_STEERING);
        s.steering_kind = GT4_U8(car + CAR_HUD_STEERING_KIND);
    }
    s.shift_lamp = r.shift_lamp;
    s.fuel = r.fuel;
    s.fuel_cap = r.fuel_cap;
        s.has_boost = r.has_boost;
    s.boost = r.boost;
    memcpy(s.tire_rgb, r.tire_rgb, sizeof s.tire_rgb);
    { /* 0039E790..0039E7C8: meter follows service state, not camera. */
        uint32_t car = gt4_race_run_car(g->run, watched_car(g));
        s.refueling = gt4_pit_refueling(GT4_U16(car + CAR_FIELD_UNK_5BC), GT4_U16(car + CAR_5BE));
    }
    s.rev_limit = r.rev_limit;
    {
        uint32_t car = gt4_race_run_car(g->run, watched_car(g));
        s.oil_sign = race_hud_oil_sign_settings(GT4_F32(car + CAR_ENGINE_WEAR + 8),
                                       GT4_F32(0x00620340u), GT4_U8(0x00620DA4u),
                                           GT4_U8(0x00620DB0u));
    }
    s.aid = r.aid;
    s.brake_lock = r.brake_lock;
    s.driving = r.driving;
    s.start_frames = r.start_frames;
    s.count_frames = r.count_frames;
    s.rolling = r.rolling;
    s.start_seconds = r.start_seconds;
    s.intro_elapsed = r.intro_elapsed;
    s.aspec_points = r.aspec_points;
    s.finished = r.finished;
    if (g->last_prepared && license_exam(g)) {
        /* RaceDisplayLicense 003BD150/003BD4F0: reference times and
           contact count belong to the examination conductor. */
        uint32_t cond = gt4_race_run_conductor(g->run);
        s.license = 1;
        for (int i = 0; i < 3; i++)
            s.license_times[i] = gt4_career_license_time(g->last_event_row, i);
        s.license_pylon_limit = GT4_U8(cond + CONDUCTOR_FIELD_UNK_F85E);
        s.license_pylons = (int16_t)GT4_U16(cond + CONDUCTOR_FIELD_UNK_1003C);
        s.license_wait = gt4_license_wait(cond, 0);
        int shown = 0;
        for (int i = 0; i < s.cars && i < 6; i++) {
            float x, y;
            if (gt4_race_run_xy(g->run, i, &x, &y) == 3)
                shown++;
        }
        s.license_rank = shown >= 2;
    }
    s.speed_scale = (float)(r.speed_steps * (g->unit == 1 ? 50 : 80));
    s.tacho_scale = r.tacho_scale;
    s.odometer = r.odometer;
    for (int i = 0; i < s.map_cars && i < MOON_MAX_CARS; i++)
        s.map_show[i] = gt4_race_run_xy(g->run, i, &s.map_x[i], &s.map_y[i]);
    if (gt4_race_run_frames(g->run) % 60 == 0) {
        int dots = 0;
        for (int i = 0; i < s.map_cars && i < MOON_MAX_CARS; i++)
            if (s.map_show[i] == 3 || s.map_show[i] == 2)
                dots++;
        fprintf(stderr, "hud map: field=%d dots=%d\n", s.map_cars, dots);
    }
    s.unit = g->unit;
    s.signal = r.signal;
    { /* func_0035FC80 reads the car's +0x712 while it has not finished */
        uint32_t car = gt4_race_run_car(g->run, 0);
        s.penalty = car && !r.finished ? (int)GT4_U16(car + CAR_FIELD_UNK_712) : 0;
    }
    s.panel = g->camera != 1 || g->start_cam_on ||
              g->tv_on; /* the onboard panel with the views from the car (and the start's) */
    if (g->replaying)
        s.panel =
            g->car_cam; /* the replay: the simple panel under the TV cameras, the gauges on the car (rv_02, rv_05) */
    if (g->bspec_ui) { /* B-Spec's display (003A2360 cases 2/3, the panel's +0x18): no gauges, the race's time, the tyres */
        uint32_t cond = gt4_race_run_conductor(g->run),
                 car = gt4_race_run_car(g->run, watched_car(g));
        s.panel = 0;
        s.bspec = 1;
        if (watched_car(g) != 0)
            memset(s.tire_rgb, 0, sizeof s.tire_rgb);
        s.total_time = GT4_U32(cond + CONDUCTOR_FIELD_RACE_CLOCK_U) / 3; /* func_00358440 */

    }
    int license_failed = 0;
    if (s.license && r.finished) {
        int32_t state;
        uint32_t time;
        license_failed = race_game_license_result(g, &state, &time) && state <= 0;
    }
    if (license_failed) {
        /* 003E0E38 "screen" owns the race viewport during failure.
           Preserve this frame before the HUD; other result primitives
           then draw over a black canvas, as the slot 03 reference. */
        g->license_screen = video_grab(g->license_screen, 0, 0, 640, 448);
        const uint8_t black[4] = {0, 0, 0, 255};
        plat_video_set_view(640, 480);
        plat_draw_quad(NULL, 0, 0, 640, 480, 0, 0, 1, 1, black);
        plat_video_set_view(640, 448);
    } else if (g->bspec_ui && race_bspec_mode(g->bspec_ui) == 1) {
        /* B-Spec's Race Monitor over the whole screen (003DA150: the race
           not drawn under it, +0x38) */
        const uint8_t black[4] = {0, 0, 0, 255};
        plat_video_set_view(640, 480);
        plat_draw_quad(NULL, 0, 0, 640, 480, 0, 0, 1, 1, black);
        g->bspec_hud = &s;
        race_bspec_draw(g->bspec_ui);
        g->bspec_hud = NULL;
        race_hud_draw_tooltip(g->hud, race_bspec_tooltip(g->bspec_ui),
                              race_bspec_light(g->bspec_ui));
        plat_video_set_view(640, 448);
    } else {
        if (g->ai_lab)
            race_hud_draw_position(g->hud, &s); /* the lab keeps position only */
        else
            race_hud_draw(g->hud, &s, g->pause ? 0.f : (float)dt); /* held with the race */
        if (g->ai_lab)
            draw_ai_lab(g, dt);
        else if (getenv("MOON_AI_LAB_TRACE"))
            lab_lap_trace(g);
        {
            gt4_elimination_hud eh;
            if (gt4_race_run_elimination_hud(g->run, &eh)) {
                static const uint8_t white[4] = {255, 255, 255, 255};
                static const uint8_t red[4] = {235, 45, 45, 255};
                static const uint8_t dark_red[4] = {105, 18, 18, 255};
                static const uint8_t dim[4] = {170, 170, 170, 210};
                unsigned phase = (gt4_race_run_frames(g->run) / 30) & 1;
                char line[160];
                uint8_t panel[4] = {0, 0, 0, 170};
                plat_draw_quad(NULL, 430, 64, 196, 86, 0, 0, 1, 1, panel);
                if (eh.warning) {
                    race_hud_text(g->hud, "hm_16#1*86,88", 528, 48, 4 | 3, red,
                                  "ELIMINATION ZONE");
                }
                snprintf(line, sizeof line, "REMAINING  %d/%d", eh.remaining, eh.field_size);
                race_hud_text(g->hud, "hm_16#1*86,88", 438, 68, 4, white, line);
                if (eh.player_last)
                    snprintf(line, sizeof line, "YOU ARE LAST");
                else
                    snprintf(line, sizeof line, "NEXT OUT  %s", eh.next_name);
                race_hud_text(g->hud, "hm_16#1*86,88", 438, 88, 4,
                              eh.warning && phase ? dark_red : red, line);
                for (int i = 0; i < eh.eliminated_count && i < 3; i++)
                    race_hud_text(g->hud, "hm_16#1*78,80", 438, 108 + i * 14, 4, dim,
                                  eh.last_names[i]);
                if (eh.warning && eh.player_last) {
                    float pulse = .09f * (1.f + sinf((float)gt4_race_run_frames(g->run) *
                                                     6.2831853f / 30.f));
                    uint8_t v[4] = {255, 0, 0, (uint8_t)(pulse * 255.f)};
                    plat_draw_quad(NULL, 0, 0, 640, 8, 0, 0, 1, 1, v);
                    plat_draw_quad(NULL, 0, 440, 640, 8, 0, 0, 1, 1, v);
                    plat_draw_quad(NULL, 0, 0, 8, 448, 0, 0, 1, 1, v);
                    plat_draw_quad(NULL, 632, 0, 8, 448, 0, 0, 1, 1, v);
                }
                if (gt4_race_run_elimination_thunder(g->run) && eh.card_kind &&
                    eh.card_age < 12) {
                    static const struct {
                        float x, y, w, h;
                    } bolt[] = {{318, 0, 5, 55}, {300, 50, 24, 5}, {304, 55, 5, 45},
                                {286, 95, 24, 5}, {292, 100, 5, 40}, {276, 135, 22, 5},
                                {282, 140, 5, 50}, {264, 185, 24, 5}, {270, 190, 5, 30}};
                    uint8_t flash[4] = {255, 255, 255, (uint8_t)((12 - eh.card_age) * 14)};
                    plat_draw_quad(NULL, 0, 0, 640, 240, 0, 0, 1, 1, flash);
                    for (unsigned b = 0; b < sizeof bolt / sizeof bolt[0]; b++)
                        plat_draw_quad(NULL, bolt[b].x, bolt[b].y, bolt[b].w, bolt[b].h, 0, 0, 1,
                                       1, white);
                }
                if (eh.card_kind && eh.card_age < 150) {
                    uint8_t card[4] = {0, 0, 0, 190};
                    uint8_t card_tint[4] = {white[0], white[1], white[2],
                                             (uint8_t)(255 - eh.card_age < 0 ? 0 : 255 - eh.card_age)};
                    plat_draw_quad(NULL, 150, 128, 340, 116, 0, 0, 1, 1, card);
                    if (eh.card_kind == 3) {
                        snprintf(line, sizeof line, "ELIMINATED - P%d", eh.card_place);
                        race_hud_text(g->hud, "hb_24#0*125,125", 320, 156, 4 | 3, card_tint,
                                      line);
                    } else if (eh.card_kind == 2) {
                        snprintf(line, sizeof line, "WINNER - %s", eh.card_name);
                        race_hud_text(g->hud, "hb_24#0*125,125", 320, 156, 4 | 3, card_tint,
                                      line);
                    } else {
                        race_hud_text(g->hud, "hb_24#0*125,125", 320, 156, 4 | 3, card_tint,
                                      eh.card_name);
                        race_hud_text(g->hud, "hm_16#1*86,88", 320, 196, 4 | 3, card_tint,
                                      "HAS BEEN ELIMINATED");
                    }
                    if (eh.card_kind != 3) {
                        snprintf(line, sizeof line, "%d REMAINING", eh.card_remaining);
                        race_hud_text(g->hud, "hm_16#1*78,80", 320, 218, 4 | 3, dim, line);
                    }
                }
            }
        }
        if (g->bspec_ui) {
            g->bspec_hud = &s;
            race_bspec_draw(g->bspec_ui);
            g->bspec_hud = NULL;
            race_hud_draw_tooltip(g->hud, race_bspec_tooltip(g->bspec_ui),
                                  race_bspec_light(g->bspec_ui));
            plat_video_set_view(640, 448);
        }
    }
    /* the results, from the player's finish (ResultArcade's movie). The
       lab's race never finishes, so it never opens a results board. */
    if (!g->ai_lab && r.finished && !g->replaying &&
        g->mission_presentation < GT4_MISSION_RETURN)
        draw_result(g, s.cars, dt);
    if (g->replaying) {
        replay_opening(g);
        replay_overlay(g);
        plat_video_set_view(640, 448);
    } else {
        race_pitmenu_draw(g->pitmenu); /* 003DD690, under the pause */
        draw_pause(g, dt);
    }
}
