/* ===== Seasonal effects, end to end: `toonui-sim seasonal-test [out_dir]` =====
 * Included by sim.c (it needs the framebuffer, pump() and dump_ppm()).
 *
 * A fake clock walks through the real calendar. LVGL's own timers run (the
 * 5-minute seasonal check, the trigger pickup, the effect tick), and then the
 * test looks at what is really on screen: pieces shown, and pixels that differ
 * from the same screen without an effect. One screenshot per effect goes to
 * out_dir. Exit 0: all passed.
 *
 * Regression: on 5 Dec 2026 Sint did not play on a Toon that had run for days;
 * it only did after a restart. The old check ran hourly from boot, so it
 * looked once at an odd hour (00:30), played 35 s with nobody there and
 * marked the day done. */
static time_t sea_fake;
static time_t sea_clock(void) { return sea_fake; }
static int sea_fails;
#define SEA_CHECK(cond, ...) do { if (!(cond)) { sea_fails++; fprintf(stderr, "[seasonal] FAIL: "); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

static void sea_set(int y, int mo, int d, int h, int mi) {
    struct tm t = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi, .tm_isdst = -1 };
    sea_fake = mktime(&t);
}

/* Let `minutes` of clock time pass, one minute at a time, with the timers running. */
static void sea_wait(int minutes) {
    for (int m = 0; m < minutes; m++) {
        sea_fake += 60;
        lv_tick_inc(60000); lv_timer_handler();     /* seasonal check, trigger pickup */
        lv_tick_inc(300);   lv_timer_handler();
    }
}

/* Let the effect itself run: 120 ticks, enough for the midnight check (every 100 ticks). */
static void sea_settle(void) { for (int i = 0; i < 120; i++) { lv_tick_inc(35); lv_timer_handler(); } }

static int sea_diff_px(const lv_color_t * base) {
    int n = 0;
    for (int y = 0; y < DISP_VER; y++)
        for (int x = 0; x < DISP_HOR; x++) {
            if (x < DISP_HOR / 3 && y < DISP_VER / 4) continue;   /* the clock tile shows the real time, which moves on */
            if (fb[y * DISP_HOR + x].full != base[y * DISP_HOR + x].full) n++;
        }
    return n;
}

static void sea_stop(void) { anim_overlay_stop(); sea_wait(1); sea_settle(); }

static const char * sea_now(void) { return anim_effect_name(anim_overlay_get_current()); }

/* Bunnies or block figures that are already running: for `steps` steps they must stay on the screen
 * and, in that time, jump up to a tile that is clearly higher than the bottom one and stand on it.
 * On the home screen that is a tile of the right-hand stack or the middle one. */
static void sea_walk_check(const char * name, int steps) {
    int outside_seen = 0, low_n = 99;
    for (int i = 0; i < steps; i++) {
        lv_tick_inc(35); lv_timer_handler();
        if (i % 20 == 0) {
            int top, ju, out;
            anim_overlay_walk_stats(&top, &ju, &out);
            outside_seen += out;
            int n = anim_overlay_visible_count();
            if (n < low_n) low_n = n;
        }
    }
    int top, ju, out;
    anim_overlay_walk_stats(&top, &ju, &out);
    fprintf(stderr, "[seasonal] %s: highest tile stood on y=%d, %d jumps up, never fewer than %d on screen\n", name, top, ju, low_n);
    SEA_CHECK(outside_seen == 0, "%s: figures left the screen (%d times)", name, outside_seen);
    SEA_CHECK(low_n >= 3, "%s: only %d on screen at the lowest", name, low_n);
    SEA_CHECK(ju >= 1, "%s: nobody jumped up to a higher tile", name);
    SEA_CHECK(top <= DISP_VER * 55 / 100, "%s: nobody stood on a tile above the bottom one (highest: y=%d)", name, top);
}

static int seasonal_test(const char * outdir) {
    srand(7);                                              /* the same random choices every run */
    char path[600];
    snprintf(path, sizeof path, "mkdir -p '%s'", outdir);
    if (system(path)) return 2;
    ui_init();
    settings.anim_enabled = 1; settings.anim_seasonal_enabled = 1;
    settings.anim_dim_enabled = 1; settings.anim_birthday_enabled = 1;
    sea_set(2026, 12, 3, 14, 30);                         /* the Toon booted here ... */
    anim_overlay_set_clock(sea_clock);
    anim_overlay_init();
    pump(50);
    lv_color_t * base = malloc(sizeof(lv_color_t) * DISP_HOR * DISP_VER);
    memcpy(base, fb, sizeof(lv_color_t) * DISP_HOR * DISP_VER);   /* the screen without an effect */

    /* 1. A Toon that runs for days, never restarted. */
    sea_wait(60 * 24);                                     /* 4 Dec 14:30 */
    SEA_CHECK(!anim_overlay_is_active(), "4 Dec: nothing may play, got %s", sea_now());
    sea_set(2026, 12, 4, 23, 50); sea_wait(30);            /* 5 Dec 00:20 */
    sea_settle();
    SEA_CHECK(anim_overlay_get_current() == ANIM_EFFECT_SINT, "5 Dec 00:20 after days of uptime: Sint expected, got %s", sea_now());
    sea_wait(60 * 12); sea_settle();                       /* 5 Dec 12:20 */
    SEA_CHECK(anim_overlay_get_current() == ANIM_EFFECT_SINT, "5 Dec 12:20: Sint must still play (all day)");
    SEA_CHECK(anim_overlay_visible_count() > 0, "5 Dec 12:20: no Sint pieces on screen");
    snprintf(path, sizeof path, "%s/sint-5dec-noon.ppm", outdir);
    dump_ppm(path);
    SEA_CHECK(sea_diff_px(base) > 2000, "5 Dec 12:20: the screen shows no Sint (%d pixels differ)", sea_diff_px(base));
    sea_set(2026, 12, 5, 23, 55); sea_wait(10); sea_settle();   /* past midnight */
    SEA_CHECK(!anim_overlay_is_active(), "6 Dec: Sint must have ended at midnight, got %s", sea_now());

    /* 2. Every seasonal date: the right effect, on screen. */
    static const struct { int y, mo, d, h; anim_effect_t e; const char * shot; } days[] = {
        { 2029, 12,  5, 12, ANIM_EFFECT_SINT,      "sint" },
        { 2027,  2, 14, 12, ANIM_EFFECT_HEARTS,    "hearts" },
        { 2026, 12, 24, 12, ANIM_EFFECT_CHRISTMAS, "christmas-24dec" },
        { 2026, 12, 26, 12, ANIM_EFFECT_CHRISTMAS, "christmas-26dec" },
        { 2026, 12, 31, 19, ANIM_EFFECT_FIREWORKS, "fireworks-eve" },
        { 2027,  1,  1,  2, ANIM_EFFECT_FIREWORKS, "fireworks-newyear" },
        { 2027,  3, 28, 12, ANIM_EFFECT_EASTER,    "easter-sunday" },
        { 2027,  3, 29, 12, ANIM_EFFECT_EASTER,    "easter-monday" },
        { 2029,  4,  1, 12, ANIM_EFFECT_EASTER,    "easter-2029" },
        { 2027,  4, 27, 12, ANIM_EFFECT_KINGSDAY,  "kingsday" },
        { 2025,  4, 26, 12, ANIM_EFFECT_KINGSDAY,  "kingsday-saturday" },   /* 27 Apr 2025 is a Sunday */
    };
    for (unsigned i = 0; i < sizeof days / sizeof days[0]; i++) {
        sea_stop();
        sea_set(days[i].y, days[i].mo, days[i].d, days[i].h, 0);
        sea_wait(6); sea_settle();
        SEA_CHECK(anim_overlay_get_current() == days[i].e, "%s: %s expected, got %s", days[i].shot,
                  anim_effect_name(days[i].e), sea_now());
        if (days[i].e != ANIM_EFFECT_FIREWORKS)       /* fireworks are drawn, not particles */
            SEA_CHECK(anim_overlay_visible_count() > 0, "%s: no pieces on screen", days[i].shot);
        snprintf(path, sizeof path, "%s/%s.ppm", outdir, days[i].shot);
        dump_ppm(path);
        SEA_CHECK(sea_diff_px(base) > (days[i].e == ANIM_EFFECT_FIREWORKS ? 50 : 250), "%s: the screen shows no effect (%d pixels differ)", days[i].shot, sea_diff_px(base));
        fprintf(stderr, "[seasonal] %-18s %-10s %6d px differ from the plain screen\n", days[i].shot, sea_now(), sea_diff_px(base));
    }

    /* 3a. A window that runs on past midnight plays on without a gap (it used to stop at
     * 00:00 and come back at the next 5-minute check). */
    static const int nights[][4] = { { 2029, 12, 24, ANIM_EFFECT_CHRISTMAS }, { 2029, 12, 31, ANIM_EFFECT_FIREWORKS } };
    for (unsigned k = 0; k < sizeof nights / sizeof nights[0]; k++) {
        sea_stop(); sea_set(nights[k][0], nights[k][1], nights[k][2], 23, 50); sea_wait(6); sea_settle();
        SEA_CHECK(anim_overlay_get_current() == (anim_effect_t)nights[k][3], "%d-%02d-%02d 23:56: expected %s, got %s",
                  nights[k][0], nights[k][1], nights[k][2], anim_effect_name((anim_effect_t)nights[k][3]), sea_now());
        int gaps = 0;
        for (int m = 0; m < 8; m++) {                     /* 23:57 .. 00:04 */
            sea_wait(1); sea_settle();
            if (anim_overlay_get_current() != (anim_effect_t)nights[k][3]) gaps++;
        }
        SEA_CHECK(gaps == 0, "%d-%02d-%02d: %s stopped around midnight (%d of 8 minutes)",
                  nights[k][0], nights[k][1], nights[k][2], anim_effect_name((anim_effect_t)nights[k][3]), gaps);
    }

    /* 3. Fireworks end at 06:00 on 1 Jan; an ordinary day plays nothing. */
    sea_set(2027, 1, 1, 5, 50); sea_wait(20); sea_settle();
    SEA_CHECK(!anim_overlay_is_active(), "1 Jan 06:10: fireworks must have ended, got %s", sea_now());
    sea_stop(); sea_set(2027, 3, 9, 12, 0); sea_wait(30); sea_settle();
    SEA_CHECK(!anim_overlay_is_active(), "9 Mar: nothing may play");
    static const int plain[][3] = { { 2027, 3, 30 }, { 2025, 4, 27 }, { 2027, 4, 8 }, { 2027, 4, 28 } };
    for (unsigned i = 0; i < sizeof plain / sizeof plain[0]; i++) {   /* day after Easter, a King's Day Sunday, early April */
        sea_stop(); sea_set(plain[i][0], plain[i][1], plain[i][2], 12, 0); sea_wait(30); sea_settle();
        SEA_CHECK(!anim_overlay_is_active(), "%d-%02d-%02d: nothing may play, got %s", plain[i][0], plain[i][1], plain[i][2], sea_now());
    }

    /* Easter: bunnies hop around, and some hop up to sit on a higher tile. Watch 90 s. */
    sea_stop(); sea_set(2028, 4, 16, 12, 0); sea_wait(6); sea_settle();
    SEA_CHECK(anim_overlay_get_current() == ANIM_EFFECT_EASTER, "16 Apr 2028: Easter expected, got %s", sea_now());
    sea_walk_check("easter bunnies", 2600);

    /* 4. Stopped by the user: it stays stopped that day; the next seasonal day plays again. */
    sea_stop(); sea_set(2029, 2, 14, 9, 0); sea_wait(6); sea_settle();
    SEA_CHECK(anim_overlay_get_current() == ANIM_EFFECT_HEARTS, "14 Feb 09:06: hearts expected, got %s", sea_now());
    anim_overlay_stop(); sea_wait(20); sea_settle();
    SEA_CHECK(!anim_overlay_is_active(), "14 Feb: stopped by the user, must not restart");
    sea_set(2027, 12, 5, 8, 0); sea_wait(6); sea_settle();
    SEA_CHECK(anim_overlay_get_current() == ANIM_EFFECT_SINT, "5 Dec 2027: Sint expected, got %s", sea_now());

    /* 5. A manual effect is not replaced; with the switches off nothing starts. */
    sea_stop(); sea_set(2027, 12, 24, 9, 0);
    anim_overlay_trigger(ANIM_EFFECT_BALLOONS, 0); sea_wait(15); sea_settle();
    SEA_CHECK(anim_overlay_get_current() == ANIM_EFFECT_BALLOONS, "a manual effect was replaced by %s", sea_now());
    sea_stop(); settings.anim_seasonal_enabled = 0;
    sea_set(2028, 2, 14, 12, 0); sea_wait(15); sea_settle();
    SEA_CHECK(!anim_overlay_is_active(), "seasonal switch off: nothing may start");
    settings.anim_seasonal_enabled = 1; settings.anim_enabled = 0;
    sea_set(2028, 12, 5, 12, 0); sea_wait(15); sea_settle();
    SEA_CHECK(!anim_overlay_is_active(), "animations off: nothing may start");

    /* 5b. Snow by the weather (#141): on an ordinary day snow starts when it snows now or the next
     * 3-hour slot has snow, plays on for an hour after the snow is gone, then stops; a second shower
     * the same day plays again; stopped by the user it stays stopped. 2-5 Jan is no snow date any more. */
    sea_stop(); settings.anim_enabled = 1;
    {
        char ci[8], h1[8];
        snprintf(ci, sizeof ci, "%s", weather_state.current_icon);
        snprintf(h1, sizeof h1, "%s", weather_state.hours[1].icon);
        int conn = weather_state.connected, hc = weather_state.hour_count;
        weather_state.connected = 1; weather_state.hour_count = 6;
        strcpy(weather_state.current_icon, "a"); strcpy(weather_state.hours[1].icon, "a");
        sea_set(2030, 1, 3, 12, 0); sea_wait(30); sea_settle();
        SEA_CHECK(!anim_overlay_is_active(), "3 Jan without snow: nothing may play, got %s", sea_now());
        sea_set(2030, 1, 15, 10, 0);
        strcpy(weather_state.current_icon, "t");                     /* it snows */
        sea_wait(6); sea_settle();
        SEA_CHECK(anim_overlay_get_current() == ANIM_EFFECT_SNOW, "snowing: snow expected, got %s", sea_now());
        snprintf(path, sizeof path, "%s/snow-weather.ppm", outdir);
        dump_ppm(path);
        strcpy(weather_state.current_icon, "a");                     /* it stops */
        sea_wait(40); sea_settle();
        SEA_CHECK(anim_overlay_get_current() == ANIM_EFFECT_SNOW, "40 min after the snow: snow must still play, got %s", sea_now());
        sea_wait(30); sea_settle();
        SEA_CHECK(!anim_overlay_is_active(), "70 min after the snow: snow must have stopped, got %s", sea_now());
        strcpy(weather_state.hours[1].icon, "u");                    /* snow expected in the next slot */
        sea_wait(6); sea_settle();
        SEA_CHECK(anim_overlay_get_current() == ANIM_EFFECT_SNOW, "snow expected later today: snow expected again, got %s", sea_now());
        anim_overlay_stop(); sea_wait(20); sea_settle();
        SEA_CHECK(!anim_overlay_is_active(), "snow stopped by the user: it must stay stopped, got %s", sea_now());
        weather_state.connected = 0; strcpy(weather_state.current_icon, "t");
        sea_set(2030, 1, 20, 12, 0); sea_wait(15); sea_settle();
        SEA_CHECK(!anim_overlay_is_active(), "no weather connection: no snow, got %s", sea_now());
        snprintf(weather_state.current_icon, sizeof weather_state.current_icon, "%s", ci);
        snprintf(weather_state.hours[1].icon, sizeof weather_state.hours[1].icon, "%s", h1);
        weather_state.connected = conn; weather_state.hour_count = hc;
    }

    /* 6. Bouncing balls: they stay on screen, land on tiles and on the floor, never end up inside a tile. */
    sea_stop(); settings.anim_enabled = 1; sea_set(2028, 6, 1, 12, 0);
    anim_overlay_trigger(ANIM_EFFECT_BALLS, 0); sea_wait(1);
    int low_seen = 99;
    for (int i = 0; i < 1800; i++) {                    /* 1800 steps of 35 ms = 63 s */
        lv_tick_inc(35); lv_timer_handler();
        if (i > 20 && i % 30 == 0) {
            int n = anim_overlay_visible_count(), th, fh, inside, dr, hv;
            if (n < low_seen) low_seen = n;
            anim_overlay_ball_stats(&th, &fh, &inside, &dr, &hv);
            SEA_CHECK(inside == 0, "balls: %d ball(s) inside a tile at step %d", inside, i);
        }
        if (i == 900) { snprintf(path, sizeof path, "%s/balls.ppm", outdir); dump_ppm(path); }
    }
    int th, fh, inside, dr, hv;
    anim_overlay_ball_stats(&th, &fh, &inside, &dr, &hv);
    /* Falling out and heavy bounces are rare by design (about 4 drops a minute on a Toon 1):
     * watch up to 4 more minutes for them, so the test does not hang on one lucky random seed. */
    for (int i = 0; i < 6800 && (dr < 1 || hv < 1); i++) {
        lv_tick_inc(35); lv_timer_handler();
        if (i % 30 == 0) anim_overlay_ball_stats(&th, &fh, &inside, &dr, &hv);
    }
    anim_overlay_ball_stats(&th, &fh, &inside, &dr, &hv);
    fprintf(stderr, "[seasonal] balls: %d bounces on tiles, %d on the floor, %d fell out and were replaced, %d heavy bounces, never fewer than %d on screen\n", th, fh, dr, hv, low_seen);
    SEA_CHECK(anim_overlay_get_current() == ANIM_EFFECT_BALLS, "balls: effect stopped by itself");
    SEA_CHECK(low_seen >= 3, "balls: only %d on screen at the lowest", low_seen);
    SEA_CHECK(th >= 5, "balls: only %d bounces on tiles (do they see the tiles?)", th);
    SEA_CHECK(dr >= 1, "balls: none fell out of the screen in five minutes");
    SEA_CHECK(hv >= 1, "balls: none bounced heavily in five minutes");
    SEA_CHECK(sea_diff_px(base) > 100, "balls: the screen shows no balls");

    /* 6b. Santa in Kerst: the team flies (on screen, moving left to right), drops presents that bounce,
     * comes back for more passes, is gone after a stop. A Toon 2: a pass every 20 s. A Toon 1: snow and Santa take
     * turns: no flake on screen while Santa flies, the snow back when he has gone. */
    {
        int passes, gifts, flying, b0[4], b1[4];
        sea_stop(); sea_set(2028, 12, 24, 12, 0);
        anim_overlay_trigger(ANIM_EFFECT_CHRISTMAS, 0); sea_wait(1);
        for (int i = 0; i < 1000 && !(anim_overlay_santa_stats(NULL, NULL, &flying, NULL), flying); i++) { lv_tick_inc(35); lv_timer_handler(); }
        for (int i = 0; i < 115; i++) { lv_tick_inc(35); lv_timer_handler(); }   /* ~4 s: halfway through the first pass */
        anim_overlay_santa_stats(&passes, &gifts, &flying, b0);
        SEA_CHECK(passes >= 1 && flying, "santa: not flying halfway through the first pass (passes %d)", passes);
        SEA_CHECK(b0[2] > 0 && b0[0] < DISP_HOR && b0[1] >= 0 && b0[3] <= DISP_VER,
                  "santa: the team is not on the screen (%d,%d - %d,%d)", b0[0], b0[1], b0[2], b0[3]);
        SEA_CHECK(sea_diff_px(base) > 3000, "santa: the screen shows no team (%d pixels differ)", sea_diff_px(base));
        snprintf(path, sizeof path, "%s/santa.ppm", outdir);
        dump_ppm(path);
        for (int i = 0; i < 20; i++) { lv_tick_inc(35); lv_timer_handler(); }
        anim_overlay_santa_stats(NULL, NULL, &flying, b1);
        SEA_CHECK(flying && b1[0] > b0[0], "santa: the team does not move to the right (x %d -> %d)", b0[0], b1[0]);
#ifdef TOON1
        int c0, c1, c2;
        anim_overlay_snow_stats(&c0, NULL, NULL, NULL, NULL);
        SEA_CHECK(anim_overlay_visible_count() == 0 && anim_overlay_snow_falling() == 0,
                  "santa on a Toon 1: %d flakes and %d dots falling while Santa flies (none wanted)",
                  anim_overlay_visible_count(), anim_overlay_snow_falling());
        for (int i = 0; i < 300 && (anim_overlay_santa_stats(NULL, NULL, &flying, NULL), flying); i++) { lv_tick_inc(35); lv_timer_handler(); }
        anim_overlay_snow_stats(&c1, NULL, NULL, NULL, NULL);
        SEA_CHECK(c1 == c0, "santa on a Toon 1: the snow lying changed while Santa flew (%d -> %d cells)", c0, c1);
        for (int i = 0; i < 60; i++) { lv_tick_inc(35); lv_timer_handler(); }    /* 2 s after Santa has gone */
        SEA_CHECK(anim_overlay_visible_count() > 0 && anim_overlay_snow_falling() > 0, "santa on a Toon 1: the snow did not come back after Santa");
        for (int i = 0; i < 300; i++) { lv_tick_inc(35); lv_timer_handler(); }   /* 10 s more snow: the piles grow again */
        anim_overlay_snow_stats(&c2, NULL, NULL, NULL, NULL);
        SEA_CHECK(c2 > c1, "santa on a Toon 1: the snow does not pile up again after Santa (%d -> %d cells)", c1, c2);
        for (int i = 0; i < 1300; i++) { lv_tick_inc(35); lv_timer_handler(); }  /* ~45 s: snow, clearing, Santa again */
        anim_overlay_santa_stats(&passes, &gifts, NULL, NULL);
        fprintf(stderr, "[seasonal] santa: %d passes, %d presents dropped, %d bounces\n", passes, gifts, anim_overlay_santa_bounces());
        SEA_CHECK(passes >= 2, "santa on a Toon 1: only %d passes (snow and Santa take turns)", passes);
#else
        for (int i = 0; i < 800; i++) { lv_tick_inc(35); lv_timer_handler(); }   /* ~28 s more */
        anim_overlay_santa_stats(&passes, &gifts, NULL, NULL);
        fprintf(stderr, "[seasonal] santa: %d passes, %d presents dropped, %d bounces\n", passes, gifts, anim_overlay_santa_bounces());
        SEA_CHECK(passes == 2, "santa: %d passes in ~32 s (one every 20 s wanted)", passes);
#endif
        SEA_CHECK(gifts >= 1, "santa: no present dropped");
        SEA_CHECK(anim_overlay_santa_bounces() >= 1, "santa: no present bounced on a text, button or picture");
        sea_stop();
        anim_overlay_santa_stats(&passes, NULL, &flying, NULL);
        SEA_CHECK(passes == 0 && !flying, "santa: still there after the stop");
    }

    /* 7. Blocky figures: they walk (the picture changes between two moments), stay on screen, and
     * the parts of a figure do not stay behind when another effect follows. */
    sea_stop(); sea_set(2028, 6, 2, 12, 0);
    anim_overlay_trigger(ANIM_EFFECT_BLOCKS, 0); sea_wait(1);
    sea_settle();
    lv_color_t * snap = malloc(sizeof(lv_color_t) * DISP_HOR * DISP_VER);
    memcpy(snap, fb, sizeof(lv_color_t) * DISP_HOR * DISP_VER);
    SEA_CHECK(anim_overlay_visible_count() >= 4, "blocks: only %d figures on screen", anim_overlay_visible_count());
    SEA_CHECK(sea_diff_px(base) > 1500, "blocks: the screen shows no figures (%d pixels differ)", sea_diff_px(base));
    snprintf(path, sizeof path, "%s/blocks.ppm", outdir);
    dump_ppm(path);
    for (int i = 0; i < 300; i++) { lv_tick_inc(35); lv_timer_handler(); }   /* 10 s of walking */
    SEA_CHECK(sea_diff_px(snap) > 800, "blocks: the figures do not move (%d pixels differ after 10 s)", sea_diff_px(snap));
    sea_walk_check("block figures", 2600);        /* 90 s: they jump up to the higher tiles */
    sea_stop();
    anim_overlay_trigger(ANIM_EFFECT_CONFETTI, 0); sea_wait(1); sea_settle();
    SEA_CHECK(anim_overlay_visible_count() > 0, "confetti after the figures: nothing on screen");
    sea_stop(); sea_settle();
    /* the weather icons move on their own (1 s timer): let them come to rest for this compare */
    settings.weather_anim_enabled = 0;
    for (int i = 0; i < 60; i++) { lv_tick_inc(35); lv_timer_handler(); }
    settings.weather_anim_enabled = 1;
    SEA_CHECK(sea_diff_px(base) < 50, "after stopping, %d pixels still differ from the plain screen", sea_diff_px(base));
    free(snap);

    /* 7b. Birthday: balloons with paper garlands. The flags hang (many of them), swing (the top
     * strip changes between two moments), are not there for another effect, and the balloons
     * are fewer than before to pay for them (7, or 3 on a Toon 1). */
    sea_stop(); sea_set(2028, 6, 2, 12, 0);
    anim_overlay_trigger(ANIM_EFFECT_BALLOONS, 0); sea_wait(1);
    sea_settle();
    SEA_CHECK(anim_overlay_garland_count() >= 15, "garland: only %d flags hang on screen", anim_overlay_garland_count());
    int nb = anim_overlay_visible_count();      /* the balloons; the flags are counted apart */
#ifdef TOON1
    SEA_CHECK(nb >= 1 && nb <= 3, "birthday: %d balloons on a Toon 1 (3 wanted)", nb);
#else
    SEA_CHECK(nb >= 1 && nb <= 7, "birthday: %d balloons (7 wanted)", nb);
#endif
    {
        /* swing: compare the top strip (flags only, balloons are mostly lower) over 2 s, several times */
        int moved = 0;
        for (int k = 0; k < 6; k++) {
            lv_color_t * s0 = malloc(sizeof(lv_color_t) * DISP_HOR * 30);
            memcpy(s0, fb, sizeof(lv_color_t) * DISP_HOR * 30);
            for (int i = 0; i < 40; i++) { lv_tick_inc(35); lv_timer_handler(); }
            for (int y = 0; y < 30; y++)
                for (int x = 0; x < DISP_HOR; x++)
                    if (fb[y * DISP_HOR + x].full != s0[y * DISP_HOR + x].full) moved++;
            free(s0);
        }
        SEA_CHECK(moved > 300, "garland: the flags do not swing (%d pixels changed in the top strip)", moved);
    }
    sea_stop();
    SEA_CHECK(anim_overlay_garland_count() == 0, "garland: %d flags left after stopping", anim_overlay_garland_count());
    anim_overlay_trigger(ANIM_EFFECT_CONFETTI, 0); sea_wait(1); sea_settle();
    SEA_CHECK(anim_overlay_garland_count() == 0, "garland: %d flags shown with confetti", anim_overlay_garland_count());
    sea_stop(); sea_settle();

    /* 7c. Christmas: the Snow effect (flakes, dots that pile up), lights, ornaments and star toppers. The ornaments
     * keep clear of the lights band and of every text, button and picture; the lights change
     * only every 6 to 10 s; nothing is left after stopping. */
    sea_stop(); sea_set(2028, 12, 25, 12, 0);
    anim_overlay_trigger(ANIM_EFFECT_CHRISTMAS, 0); sea_wait(1);
    sea_settle();
#ifdef TOON1
    {   /* a Toon 1 (XMAS_LIGHT): Kerst is the snow of Sneeuw and Santa taking turns, no decorations */
        int no, nt, nbulb, cells, passes;
        for (int i = 0; i < 30000 / 35; i++) { lv_tick_inc(35); lv_timer_handler(); }
        anim_overlay_xmas_stats(&no, &nt, &nbulb, NULL);
        anim_overlay_snow_stats(&cells, NULL, NULL, NULL, NULL);
        anim_overlay_santa_stats(&passes, NULL, NULL, NULL);
        int nf = anim_overlay_visible_count();
        SEA_CHECK(no + nt + nbulb == 0, "christmas on a Toon 1: %d decorations (none wanted)", no + nt + nbulb);
        SEA_CHECK(cells >= 3, "christmas on a Toon 1: after 30 s only %d cells of snow lie (it must pile up as with Snow)", cells);
        SEA_CHECK(nf <= 4, "christmas on a Toon 1: %d flakes (4 at most)", nf);
        SEA_CHECK(passes >= 1, "christmas on a Toon 1: %d Santa passes in 30 s (1 at least)", passes);
        snprintf(path, sizeof path, "%s/christmas-piles.ppm", outdir);
        dump_ppm(path);
    }
#else
    {
        int no, nt, nbulb, ls0, ls1;
        anim_overlay_xmas_stats(&no, &nt, &nbulb, &ls0);
        SEA_CHECK(no >= 3, "christmas: only %d ornaments hang", no);
        SEA_CHECK(nt >= 2, "christmas: only %d star toppers", nt);
        SEA_CHECK(nbulb >= 20, "christmas: only %d light bulbs", nbulb);
        int nf = anim_overlay_visible_count();
#ifdef TOON1
        SEA_CHECK(nf >= 1 && nf <= 4, "christmas: %d flakes on a Toon 1 (4 wanted)", nf);
#else
        SEA_CHECK(nf >= 1 && nf <= 6, "christmas: %d flakes (6 wanted)", nf);
#endif
        for (int i = 0; i < 8; i++) {
            int b[4], r[4];
            if (!anim_overlay_xmas_orn_box(i, b)) continue;
            SEA_CHECK(b[1] >= 30 * DISP_HOR / 800, "christmas: ornament %d hangs in the lights (top %d)", i, b[1]);
            int hung = 0;                         /* it hangs from the underside of something visible */
            for (int k = 0; anim_overlay_xmas_obstacle(k, r); k++) {
                int sx = (b[0] + b[2]) / 2;
                if (sx >= r[0] && sx <= r[2] && b[1] >= r[1] && b[1] <= r[3]) { hung = 1; continue; }   /* what it hangs on */
                SEA_CHECK(b[2] < r[0] || b[0] > r[2] || b[3] < r[1] || b[1] > r[3],
                          "christmas: ornament %d (%d,%d-%d,%d) covers obstacle %d (%d,%d-%d,%d)",
                          i, b[0], b[1], b[2], b[3], k, r[0], r[1], r[2], r[3]);
            }
            SEA_CHECK(hung, "christmas: ornament %d (%d,%d) hangs on nothing visible", i, (b[0] + b[2]) / 2, b[1]);
        }
        /* 30 s at one change per 6 to 10 s: 2 to 5 changes (with 10 s
         * gaps a 30 s window can hold only 2), never more */
        for (int i = 0; i < 30000 / 35; i++) { lv_tick_inc(35); lv_timer_handler(); }
        anim_overlay_xmas_stats(NULL, NULL, NULL, &ls1);
        SEA_CHECK(ls1 - ls0 >= 2 && ls1 - ls0 <= 5, "christmas: the lights changed %d times in 30 s", ls1 - ls0);
        int cells;
        anim_overlay_snow_stats(&cells, NULL, NULL, NULL, NULL);
        SEA_CHECK(cells >= 3, "christmas: after 30 s only %d cells of snow lie (the snow must pile up as with Snow)", cells);
        snprintf(path, sizeof path, "%s/christmas-piles.ppm", outdir);
        dump_ppm(path);
    }
#endif
    sea_stop();
    {
        int no, nt, nbulb;
        anim_overlay_xmas_stats(&no, &nt, &nbulb, NULL);
        SEA_CHECK(no + nt + nbulb == 0, "christmas: %d decorations left after stopping", no + nt + nbulb);
        int cells;
        anim_overlay_snow_stats(&cells, NULL, NULL, NULL, NULL);
        SEA_CHECK(cells == 0, "christmas: %d cells of snow left after stopping", cells);
    }
    sea_stop(); sea_settle();

    /* 7d. Snow: dots stay lying on what is visible, never too high, slide off, and fall when what
     * they lie on goes away (here: the dim screen comes, where the tiles cannot be seen). */
    sea_stop();
    settings.anim_dim_enabled = 1;
    anim_overlay_trigger(ANIM_EFFECT_SNOW, 0);
    for (int i = 0; i < 60000 / 35; i++) { lv_tick_inc(35); lv_timer_handler(); }   /* a minute */
    {
        int cells, maxh, slides, drops, pieces, b[4];
        anim_overlay_snow_stats(&cells, &maxh, &slides, &drops, &pieces);
        SEA_CHECK(cells >= 5, "snow: after a minute only %d cells of snow lie", cells);
        SEA_CHECK(maxh <= anim_overlay_snow_hmax(), "snow: a pile of %d px (at most %d)", maxh, anim_overlay_snow_hmax());
        snprintf(path, sizeof path, "%s/snow-home.ppm", outdir);
        dump_ppm(path);
        anim_overlay_snow_stick(1);                         /* every dot sticks: the piles must slide off */
        for (int i = 0; i < 60000 / 35; i++) {
            lv_tick_inc(35); lv_timer_handler();
            anim_overlay_snow_stats(NULL, &maxh, NULL, NULL, NULL);
            if (maxh > anim_overlay_snow_hmax()) break;
        }
        int slides1;
        anim_overlay_snow_stats(&cells, &maxh, &slides1, &drops, &pieces);
        /* Where snow can lie is decided by what is on the screen, and the clock tile shows the time of day: at some
         * minutes a minute is not enough for a pile to fill up and slide (seen in CI on a Toon 1, and here at 18:08).
         * Give it up to three minutes more, as long as no pile got too high. */
        for (int i = 0; i < 180000 / 35 && slides1 <= slides && maxh <= anim_overlay_snow_hmax(); i++) {
            lv_tick_inc(35); lv_timer_handler();
            anim_overlay_snow_stats(&cells, &maxh, &slides1, &drops, &pieces);
        }
        SEA_CHECK(maxh <= anim_overlay_snow_hmax(), "snow: with every dot sticking a pile got %d px", maxh);
        SEA_CHECK(slides1 > slides, "snow: with every dot sticking no pile slid off");
        snprintf(path, sizeof path, "%s/snow-home-full.ppm", outdir);
        dump_ppm(path);
        anim_overlay_snow_stick(5);
        ui_dim_now();
        for (int i = 0; i < 3000 / 35; i++) { lv_tick_inc(35); lv_timer_handler(); }
        int drops1;
        anim_overlay_snow_stats(NULL, NULL, NULL, &drops1, NULL);
        SEA_CHECK(drops1 > drops, "snow: the home screen went away, but none of its snow fell");
        for (int i = 0; i < 60000 / 35; i++) { lv_tick_inc(35); lv_timer_handler(); }
        int ntile = 0, nsurf = 0;
        for (int i = 0; anim_overlay_snow_surface(i, b); i++) { nsurf++; ntile += b[3]; }
        SEA_CHECK(nsurf >= 1, "snow: no snow lies on the dim screen after a minute");
        SEA_CHECK(ntile == 0, "snow: %d piles on tiles of the dim screen (they cannot be seen)", ntile);
        snprintf(path, sizeof path, "%s/snow-dim.ppm", outdir);
        dump_ppm(path);
        ui_wake_now();
        /* The dim screen's snow falls out within a few seconds. One look at exactly 5 s failed now and
         * then: a text of the home screen that changes with the real time (the sim does not fake the
         * UI's clock) can drop its snow just then. So: at most 4 pieces at some moment from 5 to 10 s;
         * snow that keeps swirling fails all of them. */
        for (int i = 0; i < 5000 / 35; i++) { lv_tick_inc(35); lv_timer_handler(); }
        int pmin = 1 << 30;
        for (int k = 0; k <= 10; k++) {
            anim_overlay_snow_stats(NULL, NULL, NULL, NULL, &pieces);
            if (pieces < pmin) pmin = pieces;
            if (pmin <= 4) break;
            for (int i = 0; i < 500 / 35; i++) { lv_tick_inc(35); lv_timer_handler(); }
        }
        pieces = pmin;
        SEA_CHECK(pieces <= 4, "snow: still %d falling pieces on screen 5 to 10 s after waking", pieces);
    }
    sea_stop();
    {
        int cells;
        anim_overlay_snow_stats(&cells, NULL, NULL, NULL, NULL);
        SEA_CHECK(cells == 0, "snow: %d cells left after stopping", cells);
    }
    settings.anim_dim_enabled = 1;

    /* 8. The weather icons follow the switches: they move with everything on, stand still with
     * "Animaties aan" off, and move on the dim screen too, also with "In dimstand" off (that switch
     * is for the overlay effects). (The weather timer is 1 s; 2600 steps of 35 ms are 91 ticks.) */
    sea_stop();
    settings.anim_enabled = 1; settings.weather_anim_enabled = 1; settings.anim_dim_enabled = 0;
    unsigned wx0, wx1, wx2, wx3, wxt;
    wxicon_stats(&wx0, &wxt);
    for (int i = 0; i < 2600; i++) { lv_tick_inc(35); lv_timer_handler(); }
    wxicon_stats(&wx1, &wxt);
    SEA_CHECK(wx1 >= wx0 + 5, "weather icons: only %u animations started with everything on", wx1 - wx0);
    settings.anim_enabled = 0;
    for (int i = 0; i < 2600; i++) { lv_tick_inc(35); lv_timer_handler(); }
    wxicon_stats(&wx2, &wxt);
    SEA_CHECK(wx2 == wx1, "weather icons: %u animations started with the master switch off", wx2 - wx1);
    settings.anim_enabled = 1;
    ui_dim_now();
    for (int i = 0; i < 2600; i++) { lv_tick_inc(35); lv_timer_handler(); }
    wxicon_stats(&wx3, &wxt);
    SEA_CHECK(wx3 >= wx2 + 5, "weather icons: only %u animations started on the dim screen with \"In dimstand\" off", wx3 - wx2);
    ui_wake_now();
    for (int i = 0; i < 100; i++) { lv_tick_inc(35); lv_timer_handler(); }

    free(base);
    fprintf(stderr, sea_fails ? "[seasonal] %d FAILED\n" : "[seasonal] all passed\n", sea_fails);
    return sea_fails ? 1 : 0;
}
