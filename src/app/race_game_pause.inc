/* the pause menu (RacePause): Escape or the pad's Start holds the race;
   the arrows and Enter (the pad's D-pad and A) go to its movie. A: the
   game's own pause button handling (Start again, Triangle) is not read;
   Escape / Start in the menu continues. */
static void pause_sound(void *user, const char *name)
{
    race_game *g = user;
    race_audio_menu_sound(g->audio, name, g->se_volume);
}
static int prepare_pause(race_game *g)
{
    if (g->replaying) return 1;
    if (!g->pause_ready) {
        int confirm = !g->split && g->last_prepared && g->last_desc.event_row && !g->last_desc.license;
        g->pause_ready = race_pause_open(g->vol,
            g->split || (g->last_prepared && license_exam(g)), !g->split,
            confirm, NULL, NULL);
        /* An unavailable asset must not keep the loading screen forever. */
        if (!g->pause_ready) return 1;
    }
    return race_pause_prepare(g->pause_ready);
}
static void pause_toggle(race_game *g)
{
    if (g->replaying) {
        g->held = !g->held;
        return;
    } /* the replay: its own hold */
    if (g->pause) {
        g->pause_ready = g->pause;
        g->pause = NULL;
        race_audio_pause(g->audio, 0);
        return;
    }
    if ((!g->split && g->finished >= 0) || g->result)
        return;
    /* the Arcade's RacePause as every capture holds it: +0x28 retry 0,
       +0x30 screen setting 1, +0x2C confirm 0. The replay's the same
       (A: no capture of a replay's; func_003C2D80 makes every pause with
       retry 0, and only the race worlds set it) */
    /* 003BBF90 +0x110 sets License RacePause +0x28 to 1. The movie
       remains common/pause.strb (003C31C8, 006A2A60), not pause_license. */
    /* 003EDE50 / 003EF498 (the GT Mode event and championship worlds) set
       +0x2C to 1 unless D_00620208 (the demonstration, 0010CA50) is set:
       Exit asks to confirm. */
    int confirm =
        (!g->split && g->last_prepared && g->last_desc.event_row && !g->last_desc.license);
    if (g->pause_ready) {
        g->pause = g->pause_ready;
        g->pause_ready = NULL;
        if (!race_pause_restart(g->pause, pause_sound, g)) {
            race_pause_close(g->pause);
            g->pause = NULL;
        }
    } else
        g->pause = race_pause_open(g->vol, g->split || (g->last_prepared && license_exam(g)), !g->split,
                                   confirm, pause_sound, g);
    if (g->pause) {
        race_audio_pause(g->audio, 1); /* 0038B428: the world's vt+0x2D0 */
        plat_input_set_ffb(0, 0);
        plat_input_set_ffb(1, 0);
    }
}

/* the replay's buttons: 0 Square, 1 Circle, 2 Cross, 3 L3, 4 up, 5 down, 6 Triangle */
static void replay_button(race_game *g, int b)
{
    static const char *const modes[3] = {"ReplayModeNormal", "ReplayModeDive",
                                         "ReplayModeNormalDisplay"};
    int cars = gt4_race_run_cars(g->run);
    switch (b) {
    case 0:
        g->rmode = (g->rmode + 1) % 3;
        g->label = modes[g->rmode];
        break;
    case 1:
        g->bgm_off = !g->bgm_off;
        g->label = g->bgm_off ? "ReplayModeBGMOff" : "ReplayModeBGMOn";
        break;
    case 2:
        g->car_cam = !g->car_cam;
        if (g->tvcam)
            gt4_tvcam_reset(g->tvcam);
        return;
    case 3:
        g->fast = !g->fast;
        g->label = g->fast ? "ReplayModeAccelerate" : "ReplayModeNormalSpeed";
        break;
    case 6:
        g->zoom_on = !g->zoom_on;
        return;
    case 4:
    case 5:
        if (cars > 0)
            g->focus = (g->focus + (b == 4 ? cars - 1 : 1)) % cars;
        if (g->tvcam)
            gt4_tvcam_reset(g->tvcam);
        return;
    default:
        return;
    }
    g->label_t = 2.75; /* func_003A98E8: at once, 2.75 s, in and out in a quarter (rv_01..06) */
    g->label_out = 0;
}

void race_game_key(race_game *g, int key)
{
    if (!g || !g->ready)
        return;
    if (g->result && g->last_prepared && license_exam(g)) {
        int code = key == PLAT_KEYCODE_LEFT     ? 37
                   : key == PLAT_KEYCODE_UP     ? 38
                   : key == PLAT_KEYCODE_RIGHT  ? 39
                   : key == PLAT_KEYCODE_DOWN   ? 40
                   : key == PLAT_KEYCODE_ESCAPE ? 27
                                        : 0;
        if (code)
            race_result_key(g->result, code);
        return;
    }
    if (g->replaying) { /* the replay: Select (Backspace, P) holds it, Start (Escape) leaves */
        if (key == PLAT_KEYCODE_BACKSPACE || key == 'p')
            g->held = !g->held;
        else if (key == PLAT_KEYCODE_ESCAPE)
            g->quit = 1;
        else
            replay_button(g, key == 'd'                                ? 0
                             : key == 'm'                              ? 1
                             : key == PLAT_KEYCODE_RETURN || key == PLAT_KEYCODE_KP_ENTER ? 2
                             : key == 'f'                              ? 3
                             : key == PLAT_KEYCODE_UP                             ? 4
                             : key == PLAT_KEYCODE_DOWN                           ? 5
                             : key == 'z'                              ? 6
                                                                          : -1);
        return;
    }
    /* --ai-lab's menu: TAB opens and closes it; Enter applies (the app's
       Retry path restarts the race), Escape closes without applying. The
       race keeps running behind the panel; only the input is routed here. */
    if (g->ai_lab && key == PLAT_KEYCODE_TAB) {
        if (g->lab_panel)
            lab_close(g);
        else
            lab_open(g);
        return;
    }
    if (g->ai_lab && g->lab_panel) {
        char msg[128];
        if (key == PLAT_KEYCODE_ESCAPE) {
            lab_close(g);
            return;
        }
        if (key == PLAT_KEYCODE_RETURN || key == PLAT_KEYCODE_KP_ENTER) {
            race_lab_apply(g, msg, sizeof msg);
            return;
        }
        if (key == '[' || key == ']') {
            lab_adjust(g, 0, key == ']' ? 1 : -1);
            return;
        }
        if (key == ',' || key == '.') {
            lab_adjust(g, 1, key == '.' ? 1 : -1);
            return;
        }
        if (key == 'h' || key == 'j') {
            lab_adjust(g, 2, key == 'j' ? 1 : -1);
            return;
        }
        if (key == 'k' || key == 'l') {
            lab_adjust(g, 3, key == 'l' ? 1 : -1);
            return;
        }
        /* Up/Down select any row; Left/Right step it. The fixed shortcuts
           above stay for the original four rows. */
        if (key == PLAT_KEYCODE_UP || key == PLAT_KEYCODE_DOWN) {
            int n = 9;
            g->lab_row = key == PLAT_KEYCODE_DOWN ? (g->lab_row + 1 + n) % n : (g->lab_row - 1 + n) % n;
            if (g->lab_row < 0)
                g->lab_row = 0;
            return;
        }
        if ((key == PLAT_KEYCODE_LEFT || key == PLAT_KEYCODE_RIGHT) && g->lab_row >= 0 &&
            g->lab_row < 9) {
            lab_adjust(g, g->lab_row, key == PLAT_KEYCODE_RIGHT ? 1 : -1);
            return;
        }
    }
    if (g->ai_lab && key >= '1' && key <= '5') {
        static const char *const name[5] = {"VANILLA", "EASY", "MEDIUM", "HARD", "RUTHLESS"};
        g->ai_difficulty = key - '1'; /* 1 VANILLA .. 5 RUTHLESS */
        video_settings_set_ai_difficulty(g->ai_difficulty);
        fprintf(stderr, "ai lab: difficulty=%s\n", name[g->ai_difficulty]);
        return;
    }
    if (g->ai_lab && key == PLAT_KEYCODE_F5) {
        static const char *const name[4] = {"chase", "roof", "free", "top"};
        g->ai_lab_view = (g->ai_lab_view + 1) % 4;
        g->inspect_on = 0;
        g->inspect_seeded = 0;
        if (g->ai_lab_view == AI_LAB_FREE_VIEW) {
            /* Seed from the live camera on the next update, so no jump. */
            g->ai_free_seeded = 0;
            g->ai_free_moved = 0;
            plat_mouse_relative(1);
        } else {
            if (plat_mouse_relative_on() && !g->cinema.on)
                plat_mouse_relative(0);
            if (g->ai_lab_view != AI_LAB_TOP_VIEW)
                g->camera = g->ai_lab_view == 0 ? 1 : 6;
        }
        fprintf(stderr, "ai lab: view=%s\n", name[g->ai_lab_view]);
        if (g->ai_lab_view == AI_LAB_TOP_VIEW)
            fprintf(stderr, "ai lab: top height=%g\n", g->ai_top_height);
        return;
    }
    if (g->ai_lab && g->ai_lab_view == AI_LAB_TOP_VIEW &&
        (key == '[' || key == ']')) {
        g->ai_top_height += key == ']' ? AI_LAB_TOP_HEIGHT_STEP
                                                     : -AI_LAB_TOP_HEIGHT_STEP;
        if (g->ai_top_height < AI_LAB_TOP_HEIGHT_MIN)
            g->ai_top_height = AI_LAB_TOP_HEIGHT_MIN;
        if (g->ai_top_height > AI_LAB_TOP_HEIGHT_MAX)
            g->ai_top_height = AI_LAB_TOP_HEIGHT_MAX;
        fprintf(stderr, "ai lab: top height=%g\n", g->ai_top_height);
        return;
    }
    if (key == PLAT_KEYCODE_ESCAPE) {
        if (g->ai_lab && g->ai_lab_view == AI_LAB_FREE_VIEW && !g->pause &&
            plat_mouse_relative_on())
            plat_mouse_relative(0);
        pause_toggle(g);
        return;
    }
    if (!g->pause && race_pitmenu_up(g->pitmenu)) {
        int c = key == PLAT_KEYCODE_LEFT                             ? 37
                : key == PLAT_KEYCODE_UP                             ? 38
                : key == PLAT_KEYCODE_RIGHT                          ? 39
                : key == PLAT_KEYCODE_DOWN                           ? 40
                : key == PLAT_KEYCODE_RETURN || key == PLAT_KEYCODE_KP_ENTER ? 13
                                                             : 0;
        if (c) {
            race_pitmenu_key(g->pitmenu, c);
            g->pit_touched |= 1;
        }
        return;
    }
    if (!g->pause)
        return;
    int code = key == PLAT_KEYCODE_LEFT                             ? 37
               : key == PLAT_KEYCODE_UP                             ? 38
               : key == PLAT_KEYCODE_RIGHT                          ? 39
               : key == PLAT_KEYCODE_DOWN                           ? 40
               : key == PLAT_KEYCODE_RETURN || key == PLAT_KEYCODE_KP_ENTER ? 13
                                                            : 0;
    if (code)
        race_pause_key(g->pause, code);
}
static void pause_input(race_game *g)
{
    if (g->split) {
        plat_pad_state p;
        int connected = plat_input_poll(1, &p);
        static const int buttons[7] = {GT4_PAD_START, GT4_PAD_UP, GT4_PAD_DOWN,
                                       GT4_PAD_LEFT, GT4_PAD_RIGHT, GT4_PAD_CROSS, GT4_PAD_CIRCLE};
        static const int codes[7] = {0, 38, 40, 37, 39, 13, 13};
        for (int k = 0; k < 7; k++) {
            int down = connected && (p.buttons & (1u << buttons[k]));
            if (down && !g->pause_keys_2p[k]) {
                if (k == 0)
                    pause_toggle(g);
                else if (g->pause)
                    race_pause_key(g->pause, codes[k]);
            }
            g->pause_keys_2p[k] = down;
        }
    }
    static const int button[7] = {
        PLAT_PAD_START,      PLAT_PAD_DPAD_UP,
        PLAT_PAD_DPAD_DOWN,  PLAT_PAD_DPAD_LEFT,
        PLAT_PAD_DPAD_RIGHT, PLAT_PAD_A, PLAT_PAD_B};
    static const int code[7] = {0, 38, 40, 37, 39, 13, 13};
    int id = plat_pad_id(0);
    g->pad = id >= 0;
    if (!g->pad || id != g->pad_id) {
        memset(g->pause_keys, 0, sizeof g->pause_keys);
        memset(g->pad_held, 0, sizeof g->pad_held);
        g->replay_back_held = 0;
        g->pad_id = id;
    }
    if (!g->pad)
        return;
    if (g->replaying) {
        /* Select is consumed by the presentation host to enter PhotoPause.
           Do not also toggle the replay hold when returning from a photo. */
        if (plat_pad_button(0, PLAT_PAD_START) && !g->pause_keys[0])
            g->quit = 1;
        g->pause_keys[0] = plat_pad_button(0, PLAT_PAD_START);
        { /* Square, Circle, Cross, L3, up, down, Triangle */
            static const int b[7] = {
                PLAT_PAD_X,       PLAT_PAD_B,
                PLAT_PAD_A,       PLAT_PAD_LEFTSTICK,
                PLAT_PAD_DPAD_UP, PLAT_PAD_DPAD_DOWN,
                PLAT_PAD_Y};
            for (int i = 0; i < 7; i++) {
                int down = plat_pad_button(0, b[i]);
                if (down && !g->pad_held[i])
                    replay_button(g, i);
                g->pad_held[i] = down;
            }
        }
        return;
    }
    for (int i = 0; i < 7; i++) {
        int down = plat_pad_button(0, button[i]);
        if (down && !g->pause_keys[i]) {
            /* 003DF978 +0xd4 -> 003EBF40: the licence result receives
               menu input too. main.c leaves pad edges to this poller;
               without this route only keyboard keys reached Retry/Exit.
               Start remains the existing draw_result confirm shortcut. */
            if (g->result && g->last_prepared && license_exam(g)) {
                if (i && i != 6)
                    race_result_key(g->result, code[i]);
            } else if (i == 0)
                pause_toggle(g);
            else if (g->pause)
                race_pause_key(g->pause, code[i]);
            else if (i != 6 && race_pitmenu_up(g->pitmenu)) {
                race_pitmenu_key(g->pitmenu, code[i]);
                g->pit_touched |= 1;
            }
        }
        g->pause_keys[i] = down;
    }
}
int race_game_quit(const race_game *g)
{
    return g && g->quit;
}

int race_game_pause_pointer(race_game *g,int enabled,float x,float y,int action)
{
    return g && g->pause ? race_pause_pointer(g->pause,enabled,x,y,action) : 0;
}

int race_game_pause_touch(race_game *g, int phase, long long id, float x, float y)
{
    return g && g->pause ? race_pause_touch(g->pause, phase, id, x, y) : 0;
}
int race_game_is_paused(const race_game *g)
{
    return g && g->pause;
}

void race_game_pause_back(race_game *g)
{
    if (g && g->pause)
        race_pause_key(g->pause, 27);
}
