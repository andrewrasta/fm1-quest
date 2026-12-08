/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* FELUCCA boot and main loop. Boot order: WDT first, boot-loop guard, fatal
 * vectors, guards; then LCD, input (TIMER5 IRQ, 10 kHz), audio (ALNK0 IRQ). */
extern uint32_t _data_start[], _data_end[], _data_load[], _bss_start[], _bss_end[];
extern uint32_t _pool_start[], _pool_end[], _rt_start[], _rt_end[], _rt_load[];


/* TIMER5 outranks ALNK0 (timer5_start): the scan keeps its pace while a half buffer renders. Nested in
 * the render it only scans and counts ms; the USB and UART polls wait for the first tick after the
 * render, so usb_poll never runs nested. The USB audio stream cannot wait (one packet per 1 ms frame, a
 * render takes up to a few ms): uac_service also runs nested. It touches only EP4 (INDEX set on every
 * access) and the consumer side of the audio ring, and usb_poll never runs nested, so the two never
 * interleave. The time spent nested is handed to the audio ISR: its load figures stay render-only.
 * (After Felucca 1.0.) */
void fm1_timer5_irq(void)
{
    static uint32_t sub, owed;
    uint32_t t0 = fm1_ticks(), usb_due = sub % 5u == 0u;
    fm1_timer5_ack();
    felucca_dbg.timer_irqs++;
    fm1_input_tick();
    {   /* milliseconds from the 24 MHz TIMER4 (robust to a late tick) */
        static uint32_t last, acc;
        acc += t0 - last;
        last = t0;
        while (acc >= 1000u * FM1_TICKS_PER_US) {
            acc -= 1000u * FM1_TICKS_PER_US;
            fm1_ms++;
        }
    }
    if (usb_due)
        owed |= 1u;                             /* 2 kHz: all USB SIE traffic lives here */
#if FELUCCA_UART
    if (sub % 5u == 2u)
        owed |= 2u;                             /* 2 kHz: <= ~7 bytes per call at 31250 baud */
#endif
    if (++sub == 10u)
        sub = 0;
    if (felucca_dbg.in_audio) {
        felucca_dbg.nested++;
#if FELUCCA_UAC
        if (usb_due)
            uac_service();
#endif
        t5_nested_ticks += fm1_ticks() - t0;
        return;
    }
    if (owed & 1u)
        usb_poll();
#if FELUCCA_UART
    if (owed & 2u)
        uart_midi_poll();
#endif
    owed = 0;
}
extern void isr_timer5(void);

static void timer5_start(void)                 /* OSC /4 = 6 MHz, PRD 600 -> 10 kHz */
{
    /* above ALNK0 (3): the tick may nest into the audio render (a few us; plain registers, the
     * MIDI rings are single-producer / single-consumer). Below it, a tick waited for the render
     * and the column it had lit stayed on longer: the LEDs shimmered, beating against the audio
     * blocks (1378 / s against the 909 / s scan) */
    fm1_timer5_start(isr_timer5, 4);
}

static void hexs(char *b, uint32_t v)
{
    uint32_t i;
    for (i = 0; i < 8u; i++)
        b[i] = "0123456789ABCDEF"[(v >> (28u - 4u * i)) & 15u];
    b[8] = 0;
}

static void fm1_fault(const fm1_crash_t *c)
{
    char b[12];
    uint32_t t0;
    fm1_audio_stop();
    lcd_fill(0, 0, 240, 240, RGB(160, 0, 0));
    draw_text_box(0, 8, 240, &FONT_S, "FELUCCA CRASH", C_WHITE, 1);
    hexs(b, c->vec);
    draw_text_box(10, 40, 220, &FONT_S, b, C_WHITE, 0);
    hexs(b, c->pc);
    draw_text_box(10, 60, 220, &FONT_S, b, C_WHITE, 0);
    hexs(b, c->emu);
    draw_text_box(10, 84, 220, &FONT_S, b, C_WHITE, 0);
    hexs(b, c->dbg);
    draw_text_box(10, 102, 220, &FONT_S, b, C_WHITE, 0);
    hexs(b, c->rets);
    draw_text_box(10, 120, 220, &FONT_S, b, C_WHITE, 0);
    t0 = fm1_ticks();
    while ((uint32_t)(fm1_ticks() - t0) < 4000u * 1000u * FM1_TICKS_PER_US)
        ;
    fm1_reboot();
}

/* power-on: three parts with their default sounds (TRK_DEF), the drum track, empty patterns */
static void felucca_init(void)
{
    uint32_t i;
    for (i = 0; i < G_COUNT; i++)
        song.g[i] = GP[i].def;
    for (i = 0; i < NTRK; i++) {
        track_t *t = &trk[i];
        track_defaults(t);
        if (i < NPART) {
            set_engine_of(t, TRK_DEF[i][0]);
            apply_preset_to(t, TRK_DEF[i][1]);   /* with its sends */
            t->engine = t->eng_req;
        }
        track_defaults_steps(t);              /* the sequencers start empty */
    }
    TDRUM->p[P_E0] = DRUM_DEFAULT_KIT;        /* the 808 kit */
    song.sel = 0;
    song.master_q12 = 2048;
    autosave_resume();                        /* the project as it was left (project.c) */
    song.g[G_SYNC] = (int16_t)lights_sync;    /* a setting of the FM-1 (panel.c) */
    q_set_var(2, q_var[2]), q_set_var(3, q_var[3]);
    q_filter_set(q_filter);   /* the Party's class choices (settings) */
    layers_init();                            /* the panel's layer buttons for the keys (ui_layers.c) */
    go_home();
    ui.force = 1;
}

/* power-on lights: a wave of lit keys runs up the keyboard (9 steps, 3 keys each; each light fades in and drifts out), then EVERY key fades in, shines
 * and fades out once: that blink is the end of the animation. Brightness is the HAL's soft level (fm1_led_lv, 0..16). */
static uint32_t boot_lv(int32_t dt, int32_t up, int32_t hold, int32_t down)      /* an envelope, ms -> 0..16 (squared: the eye is logarithmic) */
{
    int32_t b;
    if (dt < 0) return 0;
    b = dt < up ? dt * 1000 / up : dt < up + hold ? 1000 : 1000 - (dt - up - hold) * 1000 / down;
    if (b < 0) b = 0;
    return (uint32_t)(b * b / 62500);
}
/* the power-on sound: FLUTE DUST (GRAIN) plays a five-note phrase while the keys light. The master level is held up for it (the knob takes over again in the
 * main loop), and the first track is put back exactly as it was. */
static track_t boot_trk;
static const struct { uint16_t on, off; uint8_t note; } BOOT_MEL[5] = {{0, 515, 69}, {750, 1265, 72}, {1500, 2015, 76}, {2250, 2578, 74}, {2625, 2953, 72}};   /* A4 C5 E5 D5 C5 */
static void boot_keys(void)
{
    int32_t T, i;
    int16_t gs[G_COUNT];
    boot_trk = trk[0];
    for (i = 0; i < (int32_t)G_COUNT; i++) {                /* the sound as it was auditioned: the global effects at their defaults, 80 BPM */
        gs[i] = song.g[i];
        if (i != G_SLOT && i != G_DRCH && i != G_SYNC) song.g[i] = GP[i].def;
    }
    song.g[G_BPM] = 80;
    fm1_irq_off();
    set_engine_of(&trk[0], 8u);                         /* GRAIN */
    apply_preset_to(&trk[0], 2u);                       /* FLUTE DUST */
    trk[0].engine = trk[0].eng_req;
    fm1_irq_on();
    song.master_q12 = 410;                               /* 10 %: not loud */
    trk[0].p[P_LEVEL] = TP[P_LEVEL].def, trk[0].p[P_PAN] = 0, trk[0].p[P_MUTE] = 0;   /* the preset as the test heard it */
    for (T = 0; T < 3300; T += 10) {
        for (i = 0; i < 5; i++) {
            if (boot_mute) break;                      /* (menu BOOT SOUND off: the lights only) */
            if (T == (int32_t)BOOT_MEL[i].on) trk_note_on(&trk[0], BOOT_MEL[i].note, 100);
            if (T == (int32_t)BOOT_MEL[i].off) trk_note_off(&trk[0], BOOT_MEL[i].note);
        }
        for (i = 0; i + 14 < (int32_t)FM1_NKEY; i++)
            fm1_led_lv[14 + i] = (uint8_t)(T < 2430 ? boot_lv(T - (i / 3) * 270, 90, 0, 420) : boot_lv(T - 2430, 160, 120, 600));
        for (i = 0; i < 14; i++)
            fm1_led_lv[i] = (uint8_t)(T < 2430 ? 0u : boot_lv(T - 2430, 160, 120, 600));
        fm1_wdt_feed();
        fm1_delay_ms(10);
    }
    for (i = 0; i < (int32_t)FM1_NKEY; i++)
        fm1_led_lv[i] = 0;
    fm1_irq_off();
    trk[0] = boot_trk;                                  /* the track as it was (its voices are idle again) */
    for (i = 0; i < (int32_t)G_COUNT; i++) song.g[i] = gs[i];
    fm1_irq_on();
}

#if BOARD_SMK37
/* the SMK-37 Pro's 4 faders, tracks 1..4 (4 = drums), by FADER BANK (ui_input.c smk_fbank): A level, B pan
 * (P_PAN: left -64 .. right +63), C reverb send, D delay send.
 * A fader takes over only once it moves (also after a bank change), so nothing jumps. */
static void smk_faders(void)
{
    static uint8_t last[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    uint32_t i;
    if (smk_fbank_new) {                                  /* a new bank: wait for each fader to move */
        smk_fbank_new = 0;
        for (i = 0; i < 4u; i++)
            last[i] = 0xFF;
    }
    for (i = 0; i < 4u && i < NTRK; i++) {
        uint32_t v = fm1_in.fader[i];
        int16_t *pv;
        if (last[i] == 0xFF || fm1_in.frames < 200u) {   /* (the first readings settle) */
            last[i] = (uint8_t)v;
            continue;
        }
        if (v == last[i])
            continue;
        last[i] = (uint8_t)v;
        switch (smk_fbank) {
        case 1:
            trk[i].p[P_PAN] = (int16_t)clamp((int32_t)v - 64, -64, 63);
            break;
        case 2:
            pv = i == TRK_DRUM ? &song.g[G_DRREV] : &trk[i].p[P_REV];
            *pv = (int16_t)v;
            break;
        case 3:
            if (i == TRK_DRUM)
                break;
            pv = &trk[i].p[P_DLY];
            *pv = (int16_t)v;
            break;
        default:
            pv = i == TRK_DRUM ? &song.g[G_DRLVL] : &trk[i].p[P_LEVEL];
            *pv = (int16_t)v;
            break;
        }
        ui.force = 1;
    }
}

/* the wheels (stock: mux C address 4 = pitch, 5 = mod), self-calibrating: the pitch wheel's rest is its centre
 * (taken at power-on, followed slowly while it rests), each wheel's range grows to what it has reached (the
 * travel is short: raw ~445..640 pitch, ~474..629 mod on a unit). Pitch: +-G_BEND semitones in 1/4096 semitone
 * (perf_bend, voice.c) and 14-bit MIDI bend (perf_bend14, seq.c); mod: 0..127, up (lower raw) = more. */
static void smk_wheels(void)
{
    enum { DEAD = 12, SPAN0 = 80, MOD_LO = 485, MOD_HI = 615 };
    static int32_t pc, plo, phi, mlo, mhi, rest;
    int32_t p = fm1_in.wheel[0], m = fm1_in.wheel[1], d, b, b14, mw, range;
    if (fm1_in.frames < 300u)                     /* (the readings settle) */
        return;
    if (!pc) {
        pc = p;
        plo = p - SPAN0;
        phi = p + SPAN0;
        mlo = m < MOD_LO ? m : MOD_LO;
        mhi = m > MOD_HI ? m : MOD_HI;
    }
    if (p < plo)
        plo = p;
    if (p > phi)
        phi = p;
    if (m < mlo)
        mlo = m;
    if (m > mhi)
        mhi = m;
    d = p - pc;
    if (d > -DEAD && d < DEAD) {
        b = b14 = 0;
        if (++rest > 200) {                        /* resting: the centre follows a slow drift */
            pc += d > 0 ? 1 : d < 0 ? -1 : 0;
            rest = 0;
        }
    } else {
        rest = 0;
        range = 2 * 4096;
        b = d > 0 ? (d - DEAD) * range / (phi - pc - DEAD > 1 ? phi - pc - DEAD : 1)
                  : (d + DEAD) * range / (pc - plo - DEAD > 1 ? pc - plo - DEAD : 1);
        b = clamp(b, -range, range);
        b14 = d > 0 ? (d - DEAD) * 8191 / (phi - pc - DEAD > 1 ? phi - pc - DEAD : 1)
                    : (d + DEAD) * 8192 / (pc - plo - DEAD > 1 ? pc - plo - DEAD : 1);
        b14 = clamp(b14, -8192, 8191);
    }
    mw = mhi - m <= DEAD ? 0 : (mhi - m - DEAD) * 127 / (mhi - mlo - DEAD > 1 ? mhi - mlo - DEAD : 1);
    perf_bend = b;
    perf_bend14 = (int16_t)b14;
    perf_modw = (uint8_t)clamp(mw, 0, 127);
}
#endif

static void fm1_main(void)
{
    int32_t knob = 512 * 16;
    uint32_t healthy_since;
    persist_boot();
#if FELUCCA_OTA
    if (flash_ok)
        ota_boot_cleanup();                             /* staging area left by an update */
#endif
    settings_init();
    lcd_init();
    sloop_splash();                                     /* the SLOOP logo (splash.c) */
    if (felucca_dbg.magic != DBG_MAGIC) {
        memset(&felucca_dbg, 0, sizeof felucca_dbg);
        felucca_dbg.magic = DBG_MAGIC;
    }
    felucca_dbg.boots++;
    felucca_dbg.max_us = 0;
    felucca_dbg.in_audio = 0;                       /* .noinit: a reset inside the audio ISR left it set, and
                                                       TIMER5 would treat every tick as nested (no USB poll) */
    felucca_dbg.prev_stage = felucca_dbg.stage;     /* a WDT reset leaves the last breadcrumb here */
    felucca_dbg.prev_page = felucca_dbg.page;
    felucca_dbg.prev_home = felucca_dbg.home;
    felucca_dbg.prev_frames = felucca_dbg.ui_frames;
    felucca_dbg.prev_rst = fm1_boot.p3_rst;
    fm1_input_init();
    fm1_adc_init();
#if BOARD_SMK37 && FELUCCA_FLASH
    if (flash_ok)                                   /* the factory key / pad velocity curves (USRTRIM, read only) */
        smk_trim_load(fm1_xip_ptr(SMK_TRIM_FLASH));
#endif
    panel_init();
    felucca_init();
    audio_init();
    usb_start();
#if FELUCCA_UART
    uart_midi_init();
#endif
    timer5_start();
    fm1_guard_lock_top();
    fm1_irq_enable_all();
    fm1_delay_ms(30);
    boot_keys();                                        /* (the logo stays while the keys play their wave and blink) */
    lcd_fill(0, 0, 240, 240, C_BLACK);

    healthy_since = fm1_ms;
    for (;;) {
        uint32_t m = fm1_ms;
        fm1_wdt_feed();
        usb_retry(fm1_ms);
        if ((uint32_t)(m - healthy_since) >= 30000u && bootguard.pending) {
            bootguard_clear(&bootguard);     /* 30 s of this boot, even if TIMER4 survived reset */
        }
        {
            int32_t b = fm1_adc_read(FM1_ADC_BATT);     /* battery: slow IIR */
            if (b > 0)
                song.batt_raw = song.batt_raw ? song.batt_raw + (b - song.batt_raw) / 32 : b;
        }
        {
            int32_t a = fm1_adc_read(FM1_ADC_MASTER);
            if (a >= 0) {
                uint32_t k10;
                knob += (a * 16 - knob) / 8;
                k10 = (uint32_t)(knob / 16);
#if BOARD_SMK37
                {   /* the volume knob is endless here, with no position to see: a turn shows MASTER and its level in
                     * the top bar */
                    static int32_t shown = -1;
                    if (shown >= 0 && a != shown) {
                        uint32_t p = (uint32_t)a * 100u / 1023u;
                        char d[5] = {0}, *q = d;
                        if (p >= 100u)
                            *q++ = '1';
                        if (p >= 10u)
                            *q++ = (char)('0' + p / 10u % 10u);
                        *q++ = (char)('0' + p % 10u);
                        *q = '%';
                        ui_say("MASTER ", d);
                    }
                    shown = a;
                }
#endif
                song.master_q12 = (k10 * k10) >> 8;            /* 0 .. ~4096 */
            }
        }
        {   /* OCT- + OCT+ held 5 s, stopped: enter UBOOT with RAM intact (debug / update); a countdown
             * shows from 2 s, letting go cancels it. Not while playing: on the drum track these are the
             * ghost / hard modifiers, held for a long time */
            static uint32_t t0, shown;
            uint32_t both = (1u << panel.btn[B_OCTDN]) | (1u << panel.btn[B_OCTUP]);
            if ((fm1_in.buttons & both) != both || song.playing) {
                if (shown)
                    ui_say("UPDATE MODE ", "CANCELLED");
                shown = 0;
                t0 = fm1_ms;
            } else if (fm1_ms - t0 > 2000u && fm1_ms - t0 <= 5000u) {
                uint32_t left = (5000u - (fm1_ms - t0) + 999u) / 1000u;
                if (left != shown) {
                    char d[4] = {(char)('0' + left), '.', '.', 0};
                    ui_say("UPDATE MODE IN ", d);
                    shown = left;
                }
            } else if (fm1_ms - t0 > 5000u) {
                fm1_audio_stop();
#if FELUCCA_ARRANGER
                persist_flush_now();                    /* (live sections, song, project: RAM-only so far) */
#endif
                lcd_fill(0, 0, 240, 240, C_BLACK);
                draw_text_box(0, 110, 240, &FONT_S, "UBOOT", RGB(80, 120, 255), 1);
                usb_detach();
                fm1_delay_ms(30);
                bootguard.pending = 0;                  /* intentional reset: not a failed boot */
                fm1_enter_uboot();
            }
        }
#if FELUCCA_OTA
        ed_service();                                   /* web editor SysEx */
        ota_service();                                  /* M-UPGRADE handshake */
        if (usb.ota_req) {                              /* M-UPGRADE upgrade command */
            usb.ota_req = 0;
            panic_req = (1u << NTRK) - 1u;               /* every track (bit per track) */
#if FELUCCA_ARRANGER
            persist_flush_now();                        /* an update ends in a reset: RAM-only work first */
#endif
            if (flash_ok)
                ota_session();                          /* returns only if nothing was committed */
            lcd_fill(0, 0, 240, 240, C_BLACK);
            ui.force = 1;
        }
#endif
        if (usb.uboot_req) {                            /* SysEx F0 22 24 35 7D F7 from the host */
            fm1_audio_stop();
#if FELUCCA_ARRANGER
            persist_flush_now();                    /* (live sections, song, project: RAM-only so far) */
#endif
            lcd_fill(0, 0, 240, 240, C_BLACK);
            draw_text_box(0, 110, 240, &FONT_S, "UBOOT (USB)", C_WHITE, 1);
            fm1_delay_ms(20);
            usb_detach();
            fm1_delay_ms(30);
            bootguard.pending = 0;
            fm1_enter_uboot();
        }
#if FELUCCA_CDC
        cdc_task();
#endif
        felucca_dbg.ui_frames++;
        felucca_dbg.page = ui.page;
        felucca_dbg.home = ui.home;
        felucca_dbg.stage = 1;
        ui_input();
        felucca_dbg.stage = 2;
        ui_leds();
#if BOARD_SMK37
        smk_faders();
        smk_wheels();
        padled_flush();                                 /* the pads' colours, between LCD transfers */
#endif
        ui_draw();
        felucca_dbg.stage = 8;
        autosave_tick();                                /* the working project into flash, when quiet */
#if FELUCCA_ARRANGER
        sections_flush();                               /* live sections / the recorded song, when quiet */
#endif
        felucca_dbg.stage = 9;
        while (fm1_ms - m < 15u) {                               /* ~60 UI frames/s at most */
            ui_input();
#if BOARD_SMK37
            smk_wheels();                       /* (bends follow the wheel, not the screen) */
#endif
#if FELUCCA_OTA
            ed_service();                       /* editor replies without waiting for the next frame */
#endif
        }
    }
}

void fm1_cstart(void)
{
    uint32_t *s, *d, p3, src, wdt, boot_mode;
    fm1_time_init();
    fm1_reset_reason();
    p3 = fm1_boot.p3_rst;
    src = fm1_boot.rst_src;
    wdt = fm1_boot.wdt_con;
    fm1_wdt_arm(0x0D);
    if ((p3 & 1u) && !(p3 & (4u | 0x40u)))
        bootguard_clear(&bootguard);           /* a power-on (not a watchdog or soft reset): no failed boot to count */
    boot_mode = bootguard_begin(&bootguard);
    if (boot_mode == BOOT_ROM) {
        fm1_enter_uboot();
    }
    fm1_irq_init();
    for (d = _bss_start; d < _bss_end; d++)
        *d = 0;
    for (d = _pool_start; d < _pool_end; d++)
        *d = 0;
    for (s = _data_load, d = _data_start; d < _data_end; s++, d++)
        *d = *s;
    for (s = _rt_load, d = _rt_start; d < _rt_end; s++, d++)
        *d = *s;                                /* flash driver code that must run from RAM */
    fm1_mailbox_clear();
    fm1_guard_enable(FM1_GUARD_STACK | FM1_GUARD_WRITE | FM1_GUARD_BUS | FM1_GUARD_PC);
    fm1_boot.p3_rst = (uint8_t)p3;
    fm1_boot.rst_src = src;
    fm1_boot.wdt_con = (uint8_t)wdt;
#if FELUCCA_OTA
    if (boot_mode == BOOT_RECOVERY || recovery_key())
        recovery_main();
#else
    if (boot_mode == BOOT_RECOVERY) fm1_enter_uboot();
#endif
    fm1_main();
    for (;;)
        ;
}
