/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* JAZZBIENT, ambient jazz for the FM-1: the app. The browser sketch (Ambient Jazz Sketch) is the reference for every choice
 * here; the chord logic is its code, line for line.
 *
 * Pick a mood (a mode) and a key once. White keys are the scale's degrees, C is always home, and black keys never
 * play a wrong note.
 *   F3 .. E4 white   the seven chords of the mood, stacked in thirds; COLOR adds 9ths or 11ths and 13ths, dropping
 *                    any that sits a half step over a chord tone. Rootless above a bass note, each chord in the
 *                    inversion nearest the last. A chord rings until the next (hold is always on).
 *   F4 .. G5 white   single melody notes on the same scale (black keys: the white key below)
 *   C#4              fade the chord (as PLAY). F#3 a harp sweep
 *
 *   PRESETS mood  ALGORITHM key  SELECT color  MASTER volume
 *   K1 BLOOM  K2 SPACE  K3 DRIFT (how much)  K4 HARP (how often);  GLO held: K1 TAPE  K2 HAZE  K3 DRONE  K4 MELODY
 *   PLAY fade  ARP a harp sweep  SEQ Drift on / off  ENV chord voice  LFO melody voice  OCT-/+ melody octave  SAVE power-on sound  HOME the meter
 *
 * The keys: their analog readings (lib/sense.c) at the stock depth, counted at the first reading past it (no wait
 * for a velocity: every key plays at one level), and a key back down within 50 ms of letting go is the same press
 * (a bounce). Found with KEYTEST on the FM-1, 2026-12-01.
 * Part of the unity build (device/unity.c, host/plat_host.c), after lib/touch.c. */
#include "fastmath.h"
#include "jazz.h"

/* -------------------------------------------------------------- settings --- */
#define SET_MAGIC 0x414A5A31u            /* "AJZ1" */
typedef struct {
    uint32_t magic;
    uint8_t mood, key, color;
    uint8_t bloom, space, drift, harp;   /* 0..100 */
    uint8_t tape, haze, drone, mel;      /* 0..100: the GLO layer */
    uint8_t cvoice, mvoice;              /* AJ_RHODES / AJ_VIBES; AJ_RHODES .. AJ_BREATH */
    uint8_t rsv[2];
} settings_t;
static settings_t set;
static uint8_t set_dirty;
static int8_t oct;                       /* the melody's octave, -1 .. 1 (not kept) */

static void settings_defaults(void)
{
    set.magic = SET_MAGIC;
    set.mood = 0;                        /* Silent Way, D, 9ths */
    set.key = 2;
    set.color = 1;
    set.bloom = 35;
    set.space = 60;
    set.drift = 60;
    set.harp = 55;
    set.tape = 35;
    set.haze = 45;
    set.drone = 30;
    set.mel = 70;
    set.cvoice = AJ_RHODES;
    set.mvoice = AJ_BREATH;
}

static void cfg_push(void)               /* the settings to the engine */
{
    aj_cfg.bloom = (float)set.bloom * 0.01f;
    aj_cfg.space = (float)set.space * 0.01f;
    aj_cfg.tape = (float)set.tape * 0.01f;
    aj_cfg.haze = (float)set.haze * 0.01f;
    aj_cfg.drone = (float)set.drone * 0.01f;
    aj_cfg.mel = (float)set.mel * 0.01f;
    aj_cfg.chord_voice = set.cvoice;
    aj_cfg.drone_root = set.key;
}

#include "chords.h"

/* ------------------------------------------------------------- playing --- */
static struct {
    int deg;                             /* the chord sounding, -1 none */
    char name[24], notes[48];
    int v[8], vn, bass;                  /* its voicing, for MIDI's note-offs */
    uint8_t mel_held[NKEYS];             /* the melody note each key started (MIDI), 0 none */
    uint16_t pcs;                        /* the chord's pitch classes over its root, for the harp */
    int root;
    uint8_t harp_last;                   /* the last chord brought a sweep */
    uint32_t harp_at;                    /* when the last sweep was (ms) */
} play = {-1, {0}, {0}, {0}, 0, 0, {0}, 0, 0, 0, 0};

static uint32_t app_rng = 0x9E3779B9u;
static float app_rand(void)              /* 0..1 */
{
    app_rng ^= app_rng << 13;
    app_rng ^= app_rng >> 17;
    app_rng ^= app_rng << 5;
    return (float)(app_rng >> 8) * (1.0f / 16777216.0f);
}

/* a harp sweep over the chord sounding (or home's, before any): ARP, F#3, and the chords' own */
static void harp_now(float delay_s)
{
    if (play.deg < 0) {
        chord_t c = chord_for(0);
        int i;
        uint16_t pcs = 0;
        for (i = 0; i < c.n; i++)
            pcs |= (uint16_t)(1u << (c.t[i] % 12));
        aj_harp(pcs, c.root, 1.0f, delay_s);
    } else {
        aj_harp(play.pcs, play.root, 1.0f, delay_s);
    }
    play.harp_at = plat_ms();
}

static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    plat_midi_send((st >> 4) | st << 8 | d1 << 16 | d2 << 24, TO_USB);
}

static void chord_on(int d, float vel)
{
    chord_t c = chord_for(d);
    int i, b = 36 + c.root;
    uint8_t notes[8];
    if (b > 43)
        b -= 12;
    for (i = 0; i < play.vn; i++)        /* MIDI: channel 1, the last chord off, this one on */
        midi(0x80u, (uint32_t)play.v[i], 0);
    if (play.vn)
        midi(0x80u, (uint32_t)play.bass, 0);
    aj_cfg.chord_voice = set.cvoice;
    play.vn = voice_chord(&c, play.v);
    for (i = 0; i < play.vn; i++)
        notes[i] = (uint8_t)play.v[i];
    aj_chord(notes, play.vn, b, vel, d == play.deg);
    play.bass = b;
    midi(0x90u, (uint32_t)b, 100);
    for (i = 0; i < play.vn; i++)
        midi(0x90u, (uint32_t)play.v[i], 100);
    play.deg = d;
    play.root = c.root;
    play.pcs = 0;
    for (i = 0; i < c.n; i++)
        play.pcs |= (uint16_t)(1u << (c.t[i] % 12));
    /* the sketch's sweeps on chord changes: never two chords running, none within 5 s of the last; HARP how often
     * (100: every other chord). A little after the chord, later under a slow BLOOM */
    if (set.harp > 0 && !play.harp_last && plat_ms() - play.harp_at > 5000u
        && app_rand() < (float)set.harp * 0.01f) {
        float bl = (float)set.bloom * 0.01f;
        harp_now(0.1f + (0.006f + bl * bl * 3.2f) * 0.3f);
        play.harp_last = 1;
    } else {
        play.harp_last = 0;
    }
    chord_name(&c, play.name);
    play.notes[0] = 0;
    for (i = 0; i < play.vn; i++) {
        if (i)
            text_cat(play.notes, "  ");
        text_cat(play.notes, note_name(play.v[i] % 12));
    }
    text_cat(play.notes, "   over ");
    text_cat(play.notes, note_name(c.root));
}
static void chord_fade(void)
{
    int i;
    aj_fade();
    for (i = 0; i < play.vn; i++)
        midi(0x80u, (uint32_t)play.v[i], 0);
    if (play.vn)
        midi(0x80u, (uint32_t)play.bass, 0);
    play.vn = 0;
    play.deg = -1;
    play.name[0] = play.notes[0] = 0;
}
static void mel_on(uint32_t k)
{
    int n = 53 + (int)k, d = WD[n % 12] + 7 * (n / 12 - 5), note;
    d = d < 0 ? 0 : d > 14 ? 14 : d;
    note = mel_note(d + 7 * oct);
    aj_mel_on((int)k, note, set.mvoice, 0.9f);
    if (play.mel_held[k])
        midi(0x81u, play.mel_held[k], 0);
    play.mel_held[k] = (uint8_t)note;
    midi(0x91u, (uint32_t)note, 100);    /* channel 2 */
}
static void mel_off(uint32_t k)
{
    aj_mel_off((int)k);
    if (play.mel_held[k]) {
        midi(0x81u, play.mel_held[k], 0);
        play.mel_held[k] = 0;
    }
}

/* the engine in the audio interrupt. MASTER comes already squared (APP_GAIN's default): x 2.8 is the sketch's
 * (master / 80)^2 x 1.8 */
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    aj_render(lr, n, (float)master_q12 * (2.8125f / 4096.0f));
}
void app_overload(void) { aj_shed(); }   /* the render ran over 90 % of its time: the quietest fading notes go */
void app_panic(void) { aj_panic(); }

void app_init(void)
{
    if (plat_store_load(OBJ_SETTINGS, &set, sizeof set) != (int)sizeof set || set.magic != SET_MAGIC
        || set.mood >= NMOOD || set.key > 11 || set.color > 2 || set.cvoice > AJ_VIBES || set.mvoice > AJ_BREATH
        || set.bloom > 100 || set.space > 100 || set.drift > 100 || set.harp > 100 || set.tape > 100
        || set.haze > 100 || set.drone > 100 || set.mel > 100)
        settings_defaults();
    cfg_push();
    aj_init();
}

/* --------------------------------------------------------------------- UI --- */
static struct {
    char msg[2][28];
    uint32_t msg_until;
    uint32_t held, btn;                  /* keys down (after the bounce filter); buttons held */
    uint32_t pend_off[NKEYS];            /* a sensed key let go then, not yet passed on (0: none) */
    uint8_t glo, redraw, redraw_keys;
    uint32_t cpu_peak;
    uint32_t bounces;
    aj_prof_t stats;                     /* HOME's meter: the busiest block since the last press */
    uint32_t stats_until, stats_peak, stats_xruns, xruns_at;
} ui;

static void int_text(int32_t v, char *b)
{
    char t[12];
    int n = 0;
    uint32_t u = (uint32_t)(v < 0 ? -v : v);
    do
        t[n++] = (char)('0' + u % 10u);
    while ((u /= 10u) && n < 11);
    if (v < 0)
        *b++ = '-';
    while (n)
        *b++ = t[--n];
    *b = 0;
}

void app_say(const char *a, const char *b)
{
    uint32_t i;
    char t[64];
    for (i = 0; i < 27u && a && a[i]; i++)
        ui.msg[0][i] = a[i];
    ui.msg[0][i] = 0;
    for (i = 0; i < 27u && b && b[i]; i++)
        ui.msg[1][i] = b[i];
    ui.msg[1][i] = 0;
    ui.msg_until = plat_ms() + 1400u;
    ui.redraw = 1;
    if (ann_on()) {
        t[0] = 0;
        text_cat(t, ui.msg[0]);
        if (ui.msg[1][0]) {
            text_cat(t, " ");
            text_cat(t, ui.msg[1]);
        }
        ann_say(t, 0, ANN_NOW);
    }
}

static void speak(void)
{
    char t[120];
    if (ann_on() && ann_where()) {
        t[0] = 0;
        text_cat(t, MOODS[set.mood].name);
        text_cat(t, ". ");
        text_cat(t, SHARP[set.key]);
        text_cat(t, ". ");
        text_cat(t, COLOR_LONG[set.color]);
        if (play.deg >= 0) {
            text_cat(t, ". ");
            text_cat(t, play.name);
        }
        ann_say(t, 0, ANN_NOW);
    }
    ann_tick(plat_ms());
}

/* the keys: a press and a let-go each, after the bounce filter */
/* ------------------------------------------------------------------ drift --- */
/* The sketch's Drift: 4 s after the hands come off (a chord ringing), the machine plays on its own: soft figures in
 * the chord voice, Breath notes, now and then a harp sweep, and every so often another chord of the mood (never a
 * m7b5). Its bus fades in over 8 s, well behind what you play, and out in half a second when you play. DRIFT (K3) how
 * much; SEQ on and off. */
static struct {
    uint32_t last_in, last_change, tick;
    uint8_t on, saved;
} drift = {0, 0, 0, 0, 60};
#define DRIFT_LVL 0.14f                  /* the sketch's sweet spot (its Drift level 50) */

static void touch(void)                  /* a key played: Drift steps back */
{
    drift.last_in = plat_ms();
    if (drift.on) {
        drift.on = 0;
        aj_drift_level(0.0001f, 0.5f);
        ui.redraw = 1;
    }
}
static uint16_t chord_abs(void)          /* the chord's pitch classes, absolute */
{
    uint16_t m = 0;
    int x;
    for (x = 0; x < 12; x++)
        if ((play.pcs >> x) & 1u)
            m |= (uint16_t)(1u << ((play.root + x) % 12));
    return m;
}
static void figure(void)                 /* two to four chord tones, stepping one way, loosely */
{
    int pool[24], n = 0, m, i, k, cnt, dir;
    uint16_t pcs = chord_abs();
    float t = 0.05f;
    for (m = 67; m <= 86; m++)
        if ((pcs >> (m % 12)) & 1u)
            pool[n++] = m;
    if (!n)
        return;
    i = (int)(app_rand() * (float)n) % n;
    dir = app_rand() < 0.5f ? 1 : -1;
    cnt = 2 + (int)(app_rand() * 3.0f);
    for (k = 0; k < cnt && i >= 0 && i < n; k++) {
        aj_drift_note(pool[i], set.cvoice, 0.32f + app_rand() * 0.2f, t, 2.5f + app_rand() * 1.5f);
        t += 0.25f + app_rand() * 0.5f;
        i += dir * (1 + (app_rand() < 0.3f ? 1 : 0));
    }
}
static void breath_note(void)
{
    int pool[16], n = 0, m;
    uint16_t pcs = chord_abs();
    for (m = 58; m <= 72; m++)
        if ((pcs >> (m % 12)) & 1u)
            pool[n++] = m;
    if (n)
        aj_drift_note(pool[(int)(app_rand() * (float)n) % n], AJ_BREATH, 0.4f + app_rand() * 0.2f, 0.05f,
                      2.0f + app_rand() * 2.5f);
}
static int next_chord(void)              /* up a fourth or fifth mostly, now and then elsewhere; never a m7b5 */
{
    static const int STEP[7] = {3, 4, 1, 6, 5, 3, 4};
    int tries, d;
    for (tries = 0; tries < 8; tries++) {
        chord_t c;
        d = (play.deg + STEP[(int)(app_rand() * 7.0f) % 7]) % 7;
        c = chord_for(d);
        if (!(has_pc(&c, 6) && !has_pc(&c, 7) && has_pc(&c, 3)))
            return d;
    }
    return 0;
}
static void drift_tick(void)             /* four times a second */
{
    uint32_t now = plat_ms();
    float d;
    if (now - drift.tick < 250u)
        return;
    drift.tick = now;
    if ((set.drift == 0 || play.deg < 0) && drift.on) {   /* turned off, or the chord faded: it steps back */
        drift.on = 0;
        aj_drift_level(0.0001f, 1.0f);
        ui.redraw = 1;
    }
    if (set.drift == 0 || play.deg < 0 || now - drift.last_in < 4000u)
        return;
    if (!drift.on) {
        drift.on = 1;
        aj_drift_level(DRIFT_LVL, 2.7f);   /* in over 8 s */
        ui.redraw = 1;
    }
    d = (float)set.drift * 0.01f;
    if (app_rand() < 0.13f * d)
        figure();
    if (set.harp > 0 && now - play.harp_at > 20000u && app_rand() < 0.012f * d * (float)set.harp * 0.01f) {
        aj_harp(play.pcs, play.root, 0.5f, 0.05f);
        play.harp_at = now;
    }
    if (set.mvoice == AJ_BREATH && app_rand() < 0.045f * d)
        breath_note();
    if (now - drift.last_change > 9000u && app_rand() < 0.035f * d) {
        drift.last_change = now;
        chord_on(next_chord(), 0.45f);
        ui.redraw = ui.redraw_keys = 1;
    }
}

static void key_down(uint32_t k)
{
    int n = 53 + (int)k;
    touch();
    if (n < 65) {                        /* the chord half */
        if ((0x54Au >> (n % 12)) & 1u) {   /* black: gestures */
            if (n == 61) {
                chord_fade();
                app_say("FADE", "");
            } else if (n == 54) {
                harp_now(0.02f);
                app_say("HARP", "");
            }
            return;
        }
        drift.last_change = plat_ms();
        chord_on(WD[n % 12], 0.9f);
    } else {
        mel_on(k);
    }
    ui.redraw = 1;
}
static void key_up(uint32_t k)
{
    if (53 + (int)k >= 65)
        mel_off(k);                      /* chords: hold is always on */
}

/* a knob: 0..100 in steps of 2 a detent */
typedef struct {
    const char *name;
    uint8_t *v;
} knob_t;
static void knob_turn(const knob_t *kn, int32_t d)
{
    int32_t v = clamp((int32_t)*kn->v + 2 * d, 0, 100);
    char t[8];
    if (v != *kn->v) {
        *kn->v = (uint8_t)v;
        set_dirty = 1;
        cfg_push();
    }
    int_text(v, t);
    app_say(kn->name, t);
}

static void input(void)
{
    uint32_t k, btn = plat_buttons(), now = plat_ms(), raw;
    sense_ev_t e;
    int32_t d;
    while (sense_take(&e)) {             /* the 20 sensed keys */
        k = e.key;
        if (k >= NKEYS)
            continue;
        if (e.type == EV_ON) {
            if (ui.pend_off[k]) {        /* back down within 50 ms: a bounce, the same press */
                ui.pend_off[k] = 0;
                ui.bounces++;
            } else if (!(ui.held >> k & 1u)) {
                ui.held |= 1u << k;
                key_down(k);
            }
        } else if (e.type == EV_OFF && (ui.held >> k & 1u)) {
            ui.pend_off[k] = now ? now : 1u;
        }
    }
    for (k = 0; k < NKEYS; k++)
        if (ui.pend_off[k] && now - ui.pend_off[k] >= 50u) {
            ui.pend_off[k] = 0;
            ui.held &= ~(1u << k);
            key_up(k);
        }
    raw = plat_keys();                   /* the top row: on / off only */
    for (k = 0; k < NKEYS; k++) {
        uint32_t bit = 1u << k;
        if (sense_is_analog(k))
            continue;
        if ((raw & bit) && !(ui.held & bit)) {
            ui.held |= bit;
            key_down(k);
        } else if (!(raw & bit) && (ui.held & bit)) {
            ui.held &= ~bit;
            key_up(k);
        }
    }
    /* buttons */
    ui.glo = (uint8_t)((btn >> B_GLO) & 1u);
    for (k = 0; k < NB; k++) {
        uint32_t bit = 1u << k;
        char t[24];
        if (!(btn & bit) || (ui.btn & bit))
            continue;
        switch (k) {
        case B_PLAY:
            chord_fade();
            app_say("FADE", "");
            break;
        case B_ENV:
            set.cvoice = set.cvoice == AJ_RHODES ? AJ_VIBES : AJ_RHODES;
            set_dirty = 1;
            cfg_push();
            app_say("CHORDS", VOICE_NAME[set.cvoice]);
            break;
        case B_LFO:
            set.mvoice = (uint8_t)((set.mvoice + 1u) % 3u);
            set_dirty = 1;
            app_say("MELODY", VOICE_NAME[set.mvoice]);
            break;
        case B_OCTDN:
        case B_OCTUP:
            oct = (int8_t)clamp(oct + (k == B_OCTUP ? 1 : -1), -1, 1);
            t[0] = 0;
            if (oct > 0)
                text_cat(t, "+");
            int_text(oct, t + (oct > 0));
            app_say("MELODY OCTAVE", t);
            break;
        case B_SAVE:
            if (plat_store_save(OBJ_SETTINGS, &set, sizeof set) == 0) {
                set_dirty = 0;
                app_say("SAVED", "POWER-ON SOUND");
            } else {
                app_say("SAVE", "FAILED");
            }
            break;
        case B_HOME:                     /* the meter: the busiest since the last press, then measuring again */
            ui.stats = aj_prof;
            ui.stats_peak = ui.cpu_peak;
            ui.stats_xruns = plat_xruns() - ui.xruns_at;
            ui.xruns_at = plat_xruns();
            ui.cpu_peak = 0;
            aj_prof_reset();
            ui.stats_until = now + 8000u;
            ui.redraw = 1;
            break;
        case B_ARP:
            harp_now(0.02f);
            app_say("HARP", "");
            break;
        case B_SEQ:                      /* Drift on and off (K3 keeps how much) */
            if (set.drift > 0) {
                drift.saved = set.drift;
                set.drift = 0;
                if (drift.on) {
                    drift.on = 0;
                    aj_drift_level(0.0001f, 0.5f);
                }
                app_say("DRIFT", "OFF");
            } else {
                set.drift = drift.saved ? drift.saved : 60;
                app_say("DRIFT", "ON");
            }
            set_dirty = 1;
            break;
        default:
            break;
        }
        ui.redraw = 1;
    }
    if (btn != ui.btn)
        ui.redraw = 1;
    ui.btn = btn;
    /* the encoders */
    if ((d = plat_enc(EN_PRESET)) != 0) {
        int32_t m = clamp((int32_t)set.mood + d, 0, NMOOD - 1);
        if (m != set.mood) {
            set.mood = (uint8_t)m;
            set_dirty = 1;
            prev_n = 0;
        }
        app_say(MOODS[m].name, MOODS[m].mode);
        ui.redraw_keys = 1;
    }
    if ((d = plat_enc(EN_ALGO)) != 0) {
        set.key = (uint8_t)(((int32_t)set.key + d % 12 + 12) % 12);
        set_dirty = 1;
        prev_n = 0;
        cfg_push();
        app_say("KEY", note_name(set.key));
        ui.redraw_keys = 1;
    }
    if ((d = plat_enc(EN_SELECT)) != 0) {
        int32_t c = clamp((int32_t)set.color + d, 0, 2);
        if (c != set.color) {
            set.color = (uint8_t)c;
            set_dirty = 1;
            prev_n = 0;
        }
        app_say("COLOR", COLOR_LONG[c]);
        ui.redraw_keys = 1;
    }
    {
        static const char *const N0[4] = {"BLOOM", "SPACE", "DRIFT", "HARP"}, *const N1[4] = {"TAPE", "HAZE", "DRONE",
                                                                                              "MELODY"};
        uint8_t *v0[4] = {&set.bloom, &set.space, &set.drift, &set.harp}, *v1[4] = {&set.tape, &set.haze, &set.drone,
                                                                                    &set.mel};
        for (k = 0; k < 4; k++)
            if ((d = plat_enc((int)(EN_K1 + k))) != 0) {
                knob_t kn;
                kn.name = ui.glo ? N1[k] : N0[k];
                kn.v = ui.glo ? v1[k] : v0[k];
                knob_turn(&kn, d);
            }
    }
    /* the lights: the chord's key, the held keys; GLO while held, SAVE when there's something to save, ENV on vibes,
     * LFO on vibes or breath */
    {
        static const uint8_t DEG_KEY[7] = {7, 9, 11, 0, 2, 4, 6};   /* degree to its white key in the chord half */
        uint32_t keys = ui.held | (play.deg >= 0 ? 1u << DEG_KEY[play.deg] : 0u),
                 b = (ui.glo ? 1u << B_GLO : 0u) | (set_dirty ? 1u << B_SAVE : 0u)
                     | (set.cvoice == AJ_VIBES ? 1u << B_ENV : 0u) | (set.mvoice != AJ_RHODES ? 1u << B_LFO : 0u)
                     | (set.drift ? 1u << B_SEQ : 0u);
        plat_glow(1);
        plat_leds(b, keys);
    }
}

void app_input_only(void) { input(); }

/* -------------------------------------------------------------- the screen --- */
#define C_CORAL RGB(255, 138, 101)
#define C_TEAL RGB(127, 209, 200)
#define C_VIOLET RGB(26, 21, 53)
#define C_LAV RGB(167, 159, 192)
#define C_KEY RGB(43, 36, 82)

static void draw_top(void)
{
    char t[40];
    int32_t x;
    uint32_t now = plat_ms();
    /* the header: mood, key, color; GLO's layer named while it's held */
    cv_begin(240, 30, C_VIOLET);
    cv_text(8, 7, &FONT_B, MOODS[set.mood].name, C_WHITE);
    t[0] = 0;
    text_cat(t, note_name(set.key));
    text_cat(t, "  ");
    text_cat(t, COLOR_NAME[set.color]);
    x = 232 - text_w(&FONT_B, t);
    cv_text(x, 7, &FONT_B, t, C_LAV);
    cv_blit(0, 0);
    /* the chord, big; its notes (or HOME's meter) */
    cv_begin(240, 96, C_BLACK);
    if (now < ui.stats_until) {
        static const char *const PART[AP_N] = {"SETUP", "PIANOS", "BREATH", "PAD+BASS", "HARP", "DRONE", "FX"};
        char n[12];
        uint32_t j;
        int32_t x, y;
        t[0] = 0;
        text_cat(t, "CPU ");
        int_text((int32_t)plat_cpu_pct(), n);
        text_cat(t, n);
        text_cat(t, "%  PEAK ");
        int_text((int32_t)ui.stats_peak, n);
        text_cat(t, n);
        text_cat(t, "%  DROPOUTS ");
        int_text((int32_t)ui.stats_xruns, n);
        text_cat(t, n);
        cv_text(6, 2, &FONT_XS, t, ui.stats_xruns ? C_CORAL : C_WHITE);
        t[0] = 0;
        text_cat(t, "BUSIEST BLOCK ");
        int_text((int32_t)(ui.stats.total * 100u / 5805u), n);
        text_cat(t, n);
        text_cat(t, "% OF ITS TIME:");
        cv_text(6, 20, &FONT_XS, t, C_LAV);
        for (j = 0; j < AP_N; j++) {     /* each part's share (and its voices), two columns of four */
            const int cnt = j == AP_PIANO ? ui.stats.pianos : j == AP_BREATH ? ui.stats.breaths
                            : j == AP_PADBASS ? ui.stats.pads : j == AP_HARP ? ui.stats.strings : -1;
            x = j < 4 ? 6 : 124;
            y = 38 + (int32_t)(j % 4) * 14;
            t[0] = 0;
            text_cat(t, PART[j]);
            text_cat(t, " ");
            int_text((int32_t)(ui.stats.us[j] * 100u / 5805u), n);
            text_cat(t, n);
            text_cat(t, "%");
            if (cnt >= 0) {
                text_cat(t, " (");
                int_text(cnt, n);
                text_cat(t, n);
                text_cat(t, ")");
            }
            cv_text(x, y, &FONT_XS, t, C_WHITE);
        }
    } else if (play.deg >= 0) {
        const felucca_font_t *f = text_w(&FONT_L, play.name) <= 224 ? &FONT_L : &FONT_M;
        cv_text((240 - text_w(f, play.name)) / 2, 14, f, play.name, C_CORAL);
        cv_text((240 - text_w(&FONT_XS, play.notes)) / 2, 58, &FONT_XS, play.notes, C_LAV);
    } else {
        cv_text((240 - text_w(&FONT_S, "Play a chord on the left half")) / 2, 30, &FONT_S,
                "Play a chord on the left half", C_LAV);
    }
    if (now < ui.msg_until) {            /* a message: what just changed */
        cv_rect(8, 74, 224, 20, C_KEY);
        t[0] = 0;
        text_cat(t, ui.msg[0]);
        if (ui.msg[1][0]) {
            text_cat(t, "  ");
            text_cat(t, ui.msg[1]);
        }
        cv_text((240 - text_w(&FONT_XS, t)) / 2, 76, &FONT_XS, t, C_WHITE);
    }
    if (drift.on)                        /* the machine playing on its own */
        cv_text(232 - text_w(&FONT_XS, "DRIFTING"), 0, &FONT_XS, "DRIFTING", C_TEAL);
    cv_blit(0, 30);
    /* the voices and the layer */
    cv_begin(240, 22, C_BLACK);
    t[0] = 0;
    text_cat(t, "CHORDS ");
    text_cat(t, VOICE_NAME[set.cvoice]);
    cv_text(8, 3, &FONT_XS, t, C_LAV);
    t[0] = 0;
    text_cat(t, "MELODY ");
    text_cat(t, VOICE_NAME[set.mvoice]);
    if (oct) {
        text_cat(t, oct > 0 ? " +1" : " -1");
    }
    cv_text(120, 3, &FONT_XS, t, C_LAV);
    cv_blit(0, 126);
    {                                    /* the knobs' layer: K1..K4 as GLO says */
        static const char *const N0[4] = {"BLOOM", "SPACE", "DRIFT", "HARP"}, *const N1[4] = {"TAPE", "HAZE", "DRONE",
                                                                                              "MELODY"};
        const uint8_t v0[4] = {set.bloom, set.space, set.drift, set.harp}, v1[4] = {set.tape, set.haze, set.drone,
                                                                                    set.mel};
        uint32_t k;
        cv_begin(240, 30, C_BLACK);
        for (k = 0; k < 4; k++) {
            int32_t kx = 8 + (int32_t)k * 58;
            uint8_t v = ui.glo ? v1[k] : v0[k];
            uint16_t c = ui.glo ? C_TEAL : C_CORAL;
            cv_text(kx, 0, &FONT_XS, ui.glo ? N1[k] : N0[k], ui.glo ? C_TEAL : C_LAV);
            cv_rect(kx, 18, 50, 4, C_KEY);
            cv_rect(kx, 18, (int32_t)v / 2, 4, c);
        }
        cv_blit(0, 148);
    }
}

static void draw_keys(void)
{
    /* the seven chords as the keys lie, F to E */
    static const uint8_t ORDER[7] = {3, 4, 5, 6, 0, 1, 2};
    uint32_t i;
    cv_begin(240, 58, C_BLACK);
    for (i = 0; i < 7; i++) {
        int d = ORDER[i];
        int32_t x = 4 + (int32_t)i * 33;
        char name[24], sh[12];
        chord_t c = chord_for(d);
        int on = d == play.deg, j;
        chord_name(&c, name);
        for (j = 0; j < 11 && name[j] && name[j] != '('; j++)   /* the root and quality: the rest won't fit */
            sh[j] = name[j];
        sh[j] = 0;
        cv_rect(x, 4, 31, 50, on ? C_CORAL : C_KEY);
        if (d == 0)                      /* home: a mark along the top */
            cv_rect(x + 6, 8, 19, 3, on ? C_BLACK : C_LAV);
        {                                /* the root over the chord's type */
            char root[4];
            int rl = (sh[1] == '#' || sh[1] == 'b') ? 2 : 1;
            root[0] = sh[0];
            root[1] = rl > 1 ? sh[1] : 0;
            root[2] = 0;
            cv_text(x + (31 - text_w(&FONT_B, root)) / 2, 16, &FONT_B, root, on ? C_BLACK : C_WHITE);
            cv_text(x + (31 - text_w(&FONT_XS, sh + rl)) / 2, 34, &FONT_XS, sh + rl, on ? C_BLACK : C_LAV);
        }
    }
    cv_blit(0, 182);
}

void app_ui_init(void)
{
    touch_on(1);
    sn_cfg.wait = 0;                     /* the keys as KEYTEST found them (see the top) */
    sn_cfg.drive = 0;
    lcd_fill(0, 0, 240, 240, C_BLACK);
    ui.redraw = ui.redraw_keys = 1;
}

void app_frame(void)
{
    static uint32_t last_msg, last_deg = 99, last_glo;
    uint32_t now = plat_ms();
    input();
    drift_tick();
    speak();
    if (now > 3000u && plat_cpu_pct() > ui.cpu_peak)
        ui.cpu_peak = plat_cpu_pct();
    if ((uint32_t)play.deg != last_deg) {
        last_deg = (uint32_t)play.deg;
        ui.redraw = ui.redraw_keys = 1;
    }
    if (ui.glo != last_glo) {
        last_glo = ui.glo;
        ui.redraw = 1;
    }
    if (ui.stats_until && now >= ui.stats_until) {
        ui.stats_until = 0;
        ui.redraw = 1;
    }
    if (ui.msg_until != last_msg && now >= ui.msg_until) {
        last_msg = ui.msg_until;
        ui.redraw = 1;
    }
    if (ui.redraw) {
        ui.redraw = 0;
        draw_top();
    }
    if (ui.redraw_keys) {
        ui.redraw_keys = 0;
        draw_keys();
    }
}

#ifdef PLAT_HOST
int app_expect(const char *what, int *got)
{
    if (!strcmp(what, "deg"))
        *got = play.deg;
    else if (!strcmp(what, "nvoiced"))
        *got = play.vn;
    else if (!strcmp(what, "low"))
        *got = play.vn ? play.v[0] : 0;
    else if (!strcmp(what, "high"))
        *got = play.vn ? play.v[play.vn - 1] : 0;
    else if (!strcmp(what, "mood"))
        *got = set.mood;
    else if (!strcmp(what, "key"))
        *got = set.key;
    else if (!strcmp(what, "color"))
        *got = set.color;
    else if (!strcmp(what, "bloom"))
        *got = set.bloom;
    else if (!strcmp(what, "tape"))
        *got = set.tape;
    else if (!strcmp(what, "mvoice"))
        *got = set.mvoice;
    else if (!strcmp(what, "cvoice"))
        *got = set.cvoice;
    else if (!strcmp(what, "dirty"))
        *got = set_dirty;
    else if (!strcmp(what, "voices"))
        *got = aj_voices;
    else if (!strcmp(what, "held"))
        *got = (int)ui.held;
    else if (!strcmp(what, "drifting"))
        *got = drift.on;
    else if (!strcmp(what, "drift"))
        *got = set.drift;
    else if (!strcmp(what, "plucked"))
        *got = aj_plucks > 0;
    else if (!strcmp(what, "limited"))
        *got = (int)aj_limited;
    else
        return 0;
    return 1;
}
#endif
