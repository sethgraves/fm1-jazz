/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* KEYTEST: how light can a press be? The FM-1's keys are carbon pills under rubber domes, read as a voltage
 * (lib/sense.c): 1023 open, falling as the key is pressed harder. The stock threshold counts a key as pressed once
 * its reading falls below 400 (seated firmly). K1 (LIGHTNESS) raises that threshold in steps of 20, so a lighter
 * press counts; too light and keys misfire or double. The screen counts what happened so the right setting can be
 * found by playing: PLAYED (counted), MISSED (touched but never counted: a soft press the threshold refused, or a
 * brush), DOUBLES (a key counted twice in a row within 120 ms: a press that bounced), and each key's live reading.
 *
 * The 20 keys F3 to C5 have the converter; the top seven (C#5 to G5) are read only as on / off, so LIGHTNESS
 * cannot change them (marked on the screen).
 *
 * Every key plays a fixed-velocity electric piano note, held while the key is, at least 150 ms; the notes also go
 * out over USB-MIDI. PLAY resets the counts, SAVE keeps LIGHTNESS for the next power-on.
 * Part of the unity build (device/unity.c, host/plat_host.c), after lib/touch.c: sense.c's state is in scope. */
#include "fastmath.h"

#define SET_MAGIC 0x4B545331u            /* "KTS1" */
typedef struct {
    uint32_t magic;
    uint8_t light;                       /* 0 .. LIGHT_MAX: the press threshold 400 + 20 x light (400 .. 840) */
    uint8_t rsv[3];
} settings_t;
static settings_t set;
static uint8_t set_dirty;

#define LIGHT_MAX 22u
#define BOUNCE_MS 50u                    /* a key let go and back down this soon: one press (a bounce) */
#define DOUBLE_MS 120u                   /* a key counted again this soon after it let go: a double */
#define FIXED_VEL 96u

static uint32_t light_press(uint32_t l) { return 400u + 20u * l; }   /* 400 .. 840 */
static void light_apply(void)
{
    uint32_t p = light_press(set.light);
    sn_cfg.touch = 900;                  /* the pill starts to conduct */
    sn_cfg.press = (uint16_t)p;          /* counted as pressed below this */
    sn_cfg.release = (uint16_t)(p + (900u - p) / 2u);   /* let go above this (two samples running) */
    sn_cfg.wait = 0;                     /* count at the first sample below the threshold: no wait for a velocity */
    sn_cfg.drive = 0;                    /* no driven samples (they only measure force), so every sample counts */
}

/* ------------------------------------------------------------------ voices --- */
/* the main loop queues note on / off; the audio interrupt plays them: 8 voices, a phase-modulated sine whose
 * brightness falls away (an electric piano's shape), fixed level */
#define NQ 64u
static volatile uint8_t q_note[NQ], q_on[NQ];
static volatile uint32_t q_w, q_r;
static void q_push(uint32_t note, int on)
{
    uint32_t w = q_w;
    if (w - q_r >= NQ)
        return;
    q_note[w % NQ] = (uint8_t)note;
    q_on[w % NQ] = (uint8_t)on;
    q_w = w + 1u;
}

#define NV 8
#define MIN_LEN 6615u                    /* 150 ms: a quick tap still plays through its attack */
typedef struct {
    int32_t note;                        /* -1 free */
    float ph, inc, env, idx;
    uint32_t age, start;
    uint8_t held;
} voice_t;
static voice_t vo[NV];
static uint32_t v_clock;
static float gain_now;

static void v_on(uint32_t note)
{
    int i, pick = 0;
    uint32_t oldest = 0xFFFFFFFFu;
    for (i = 0; i < NV; i++)             /* the same note again: that voice; else a free one; else the oldest */
        if (vo[i].note == (int32_t)note) {
            pick = i;
            goto got;
        }
    for (i = 0; i < NV; i++) {
        if (vo[i].note < 0) {
            pick = i;
            goto got;
        }
        if (vo[i].start < oldest) {
            oldest = vo[i].start;
            pick = i;
        }
    }
got:
    vo[pick].note = (int32_t)note;
    vo[pick].inc = 440.0f * fm_exp2f(((float)note - 69.0f) / 12.0f) / 44100.0f;
    vo[pick].ph = 0.0f;
    vo[pick].env = 0.0f;
    vo[pick].idx = 1.6f;
    vo[pick].age = 0;
    vo[pick].start = ++v_clock;
    vo[pick].held = 1;
}
static void v_off(uint32_t note)
{
    int i;
    for (i = 0; i < NV; i++)
        if (vo[i].note == (int32_t)note)
            vo[i].held = 0;
}

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i, r;
    int v;
    float gain = (float)master_q12 / 4096.0f * 8300000.0f;
    while ((r = q_r) != q_w) {
        if (q_on[r % NQ])
            v_on(q_note[r % NQ]);
        else
            v_off(q_note[r % NQ]);
        q_r = r + 1u;
    }
    for (i = 0; i < n; i++) {
        float s = 0.0f;
        gain_now += (gain - gain_now) * 0.004f;
        for (v = 0; v < NV; v++) {
            voice_t *p = &vo[v];
            float a;
            if (p->note < 0)
                continue;
            if (p->age < 220u)           /* 5 ms attack */
                p->env = (float)p->age * (1.0f / 220.0f);
            else if (p->held || p->age < MIN_LEN)
                p->env *= 0.99998f;      /* ~1.1 s decay while held */
            else
                p->env *= 0.99977f;      /* ~0.1 s release */
            p->age++;
            if (p->age > MIN_LEN && !p->held && p->env < 0.0001f) {
                p->note = -1;
                continue;
            }
            p->idx *= 0.99990f;          /* the bell of the attack fades first */
            p->ph += p->inc;
            if (p->ph >= 1.0f)
                p->ph -= 1.0f;
            a = p->ph * 6.2831853f;
            s += fm_sinf(a + p->idx * fm_sinf(a)) * p->env;
        }
        s = fm_tanhf(s * 0.22f) * gain_now;
        lr[2 * i] = (int32_t)s;
        lr[2 * i + 1] = (int32_t)s;
    }
}

void app_panic(void)
{
    int i;
    for (i = 0; i < NV; i++)
        vo[i].note = -1;
}

/* --------------------------------------------------------------- settings --- */
static void settings_defaults(void)
{
    set.magic = SET_MAGIC;
    set.light = 0;
}

void app_init(void)
{
    int i;
    for (i = 0; i < NV; i++)
        vo[i].note = -1;
    if (plat_store_load(OBJ_SETTINGS, &set, sizeof set) != (int)sizeof set || set.magic != SET_MAGIC
        || set.light > LIGHT_MAX)
        settings_defaults();
}

/* --------------------------------------------------------------------- UI --- */
static struct {
    char msg[2][24];
    uint32_t msg_until;
    uint32_t held, btn;                  /* keys counted as held; buttons held */
    uint32_t off_at[NKEYS];              /* when each key last let go (ms) */
    uint32_t pend_off[NKEYS];            /* a sensed key let go at this time, not yet passed on (0: none) */
    uint32_t caught;                     /* bounces held together as one press */
    uint32_t played, missed, doubles;
    int32_t last_key;                    /* -1 none yet */
    uint8_t last_ok;                     /* the last touch counted (1) or was missed (0) */
    uint16_t last_deep;                  /* the deepest reading of the last touch */
    uint16_t last_ms;                    /* how long the last missed touch lasted */
    uint8_t bar[NKEYS];                  /* the live readings as drawn */
    uint8_t redraw, redraw_keys;
} ui;

static void text_cat(char *d, const char *s)
{
    while (*d)
        d++;
    while (*s)
        *d++ = *s++;
    *d = 0;
}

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

static void note_name(int32_t note, char *b)
{
    static const char *const N[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    char o[12];
    b[0] = 0;
    text_cat(b, N[note % 12]);
    int_text(note / 12 - 1, o);
    text_cat(b, o);
}

void app_say(const char *a, const char *b)
{
    uint32_t i;
    char t[48];
    for (i = 0; i < 23u && a && a[i]; i++)
        ui.msg[0][i] = a[i];
    ui.msg[0][i] = 0;
    for (i = 0; i < 23u && b && b[i]; i++)
        ui.msg[1][i] = b[i];
    ui.msg[1][i] = 0;
    ui.msg_until = plat_ms() + 1300u;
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
    char t[96], n[12];
    if (ann_on() && ann_where()) {
        t[0] = 0;
        text_cat(t, APP_NAME ". LIGHTNESS ");
        int_text(set.light, n);
        text_cat(t, n);
        text_cat(t, ". PLAYED ");
        int_text((int32_t)ui.played, n);
        text_cat(t, n);
        text_cat(t, ". MISSED ");
        int_text((int32_t)ui.missed, n);
        text_cat(t, n);
        text_cat(t, ". DOUBLES ");
        int_text((int32_t)ui.doubles, n);
        text_cat(t, n);
        ann_say(t, 0, ANN_NOW);
    }
    ann_tick(plat_ms());
}

static void key_on(uint32_t k)
{
    uint32_t note = 53u + k;
    q_push(note, 1);
    plat_midi_send(0x09u | 0x90u << 8 | note << 16 | FIXED_VEL << 24, TO_USB);
}
static void key_off(uint32_t k)
{
    uint32_t note = 53u + k;
    q_push(note, 0);
    plat_midi_send(0x08u | 0x80u << 8 | note << 16, TO_USB);
}

static void counted(uint32_t k, uint32_t now)
{
    if ((ui.held >> k & 1u) || (ui.off_at[k] && now - ui.off_at[k] < DOUBLE_MS))
        ui.doubles++;
    if (ui.held >> k & 1u)
        key_off(k);
    ui.played++;
    ui.held |= 1u << k;
    ui.last_key = (int32_t)k;
    ui.last_ok = 1;
    key_on(k);
    ui.redraw = 1;
}
static void let_go(uint32_t k, uint32_t now)
{
    if (!(ui.held >> k & 1u))
        return;
    ui.held &= ~(1u << k);
    ui.off_at[k] = now ? now : 1u;
    key_off(k);
    ui.redraw = 1;
}

static void light_step(int32_t d)
{
    int32_t l = clamp((int32_t)set.light + d, 0, (int32_t)LIGHT_MAX);
    if (l == (int32_t)set.light)
        return;
    set.light = (uint8_t)l;
    set_dirty = 1;
    light_apply();
    ui.redraw = ui.redraw_keys = 1;
}

static void input(void)
{
    uint32_t k, btn = plat_buttons(), now = plat_ms(), raw;
    sense_ev_t e;
    int32_t d;
    while (sense_take(&e)) {                 /* the 20 sensed keys */
        k = e.key;
        if (k >= NKEYS)
            continue;
        if (e.type == EV_ON) {
            if (ui.pend_off[k]) {            /* back down before the let-go was passed on: a bounce, still held */
                ui.pend_off[k] = 0;
                ui.caught++;
                ui.redraw = 1;
            } else {
                counted(k, now);
            }
        } else if (e.type == EV_OFF) {
            if (ui.held >> k & 1u)
                ui.pend_off[k] = now ? now : 1u;
            if (ui.last_key == (int32_t)k)
                ui.last_deep = sn_key[k].vmin;
        } else if (e.type == EV_GRAZE) {
            ui.missed++;
            ui.last_key = (int32_t)k;
            ui.last_ok = 0;
            ui.last_deep = sn_key[k].vmin;
            ui.last_ms = e.dt_ms;
            ui.redraw = 1;
        }
    }
    for (k = 0; k < NKEYS; k++)              /* a let-go that stayed let go: passed on */
        if (ui.pend_off[k] && now - ui.pend_off[k] >= BOUNCE_MS) {
            uint32_t t0 = ui.pend_off[k];
            ui.pend_off[k] = 0;
            let_go(k, t0);
        }
    raw = plat_keys();                       /* the top row: on / off only */
    for (k = 0; k < NKEYS; k++) {
        uint32_t bit = 1u << k;
        if (sense_is_analog(k))
            continue;
        if ((raw & bit) && !(ui.held & bit)) {
            counted(k, now);
            ui.last_deep = 0;
        } else if (!(raw & bit) && (ui.held & bit)) {
            let_go(k, now);
        }
    }
    for (k = 0; k < NB; k++) {
        uint32_t bit = 1u << k;
        if (!(btn & bit) || (ui.btn & bit))
            continue;
        if (k == B_PLAY) {
            ui.played = ui.missed = ui.doubles = ui.caught = 0;
            ui.last_key = -1;
            app_say("COUNTS", "RESET");
        } else if (k == B_SAVE) {
            if (plat_store_save(OBJ_SETTINGS, &set, sizeof set) == 0) {
                set_dirty = 0;
                app_say("SAVED", "");
            } else {
                app_say("SAVE", "FAILED");
            }
        }
    }
    if ((d = plat_enc(EN_K1)) != 0)
        light_step(d);
    for (k = EN_SELECT; k < NE; k++)         /* the other knobs: drained, unused */
        if (k != EN_K1)
            (void)plat_enc((int)k);
    if (btn != ui.btn)
        ui.redraw = 1;
    ui.btn = btn;
    plat_glow(1);
    plat_leds((set_dirty ? 1u << B_SAVE : 0u) | (btn & (1u << B_PLAY)), ui.held);
}

void app_input_only(void) { input(); }

/* the live reading of key k as a bar of 0..40 px (0 open) */
static uint32_t live_bar(uint32_t k)
{
    uint32_t v;
    if (!sense_is_analog(k))
        return ui.held >> k & 1u ? 40u : 0u;
    v = sn_key[k].v;
    v = v > 1023u ? 1023u : v;
    return (1023u - v) * 40u / 1023u;
}

static void count_cell(int32_t x, const char *label, uint32_t v, uint16_t c)
{
    char t[12];
    cv_text(x, 46, &FONT_XS, label, C_GRAY);
    int_text((int32_t)v, t);
    cv_text(x, 60, &FONT_B, t, c);
}

static void draw_top(void)
{
    char t[32], n[12];
    uint32_t now = plat_ms(), p = light_press(set.light);
    int32_t x;
    cv_begin(240, 32, C_BLACK);
    if (now < ui.msg_until) {
        x = cv_text(10, 6, &FONT_B, ui.msg[0], C_WHITE);
        cv_text(x + 8, 6, &FONT_B, ui.msg[1], C_HI);
    } else {
        cv_text(10, 6, &FONT_B, APP_NAME, C_WHITE);
        if (set_dirty)
            cv_text(176, 10, &FONT_XS, "SAVE KEEPS", C_DIM);
    }
    cv_blit(0, 0);

    cv_begin(240, 144, C_BLACK);
    cv_text(4, 0, &FONT_XS, "K1  LIGHTNESS", C_GRAY);
    int_text(set.light, t);
    x = cv_text(4, 12, &FONT_L, t, C_HI);
    t[0] = 0;
    text_cat(t, set.light ? "COUNTS BELOW " : "STOCK: BELOW ");
    int_text((int32_t)p, n);
    text_cat(t, n);
    cv_text(x + 12, 16, &FONT_XS, t, C_WHITE);
    cv_text(x + 12, 28, &FONT_XS, "OF 1023 (OPEN)", C_DIM);
    count_cell(4, "PLAYED", ui.played, C_HI);
    count_cell(84, "MISSED", ui.missed, ui.missed ? C_AMB : C_DIM);
    count_cell(164, "DOUBLES", ui.doubles, ui.doubles ? C_WHITE : C_DIM);
    if (ui.last_key >= 0) {                  /* the last touch: how deep it went against the threshold */
        uint32_t k = (uint32_t)ui.last_key, deep = ui.last_deep;
        if (ui.held >> k & 1u && sense_is_analog(k))
            deep = sn_key[k].vmin;
        t[0] = 0;
        text_cat(t, "LAST ");
        note_name(53 + (int32_t)k, n);
        text_cat(t, n);
        text_cat(t, ui.last_ok ? "  COUNTED" : "  MISSED ");
        if (!ui.last_ok) {
            int_text(ui.last_ms, n);
            text_cat(t, n);
            text_cat(t, "MS");
        }
        cv_text(4, 88, &FONT_XS, t, ui.last_ok ? C_HI : C_AMB);
        if (sense_is_analog(k)) {
            t[0] = 0;
            text_cat(t, "DEEPEST ");
            int_text((int32_t)deep, n);
            text_cat(t, n);
            cv_text(150, 88, &FONT_XS, t, C_GRAY);
        } else {
            cv_text(150, 88, &FONT_XS, "NO SENSOR", C_DIM);
        }
    } else {
        cv_text(4, 88, &FONT_XS, "PRESS KEYS SOFTLY, THEN NORMALLY", C_GRAY);
    }
    cv_rect(4, 106, 232, 10, C_LINE);        /* depth: open at the left, pressed flat at the right */
    if (ui.last_key >= 0 && sense_is_analog((uint32_t)ui.last_key)) {
        uint32_t deep = ui.held >> ui.last_key & 1u ? sn_key[ui.last_key].vmin : ui.last_deep;
        cv_rect(4, 106, deep < 1023u ? (int32_t)((1023u - deep) * 232u / 1023u) : 0, 10, ui.last_ok ? C_HI : C_AMB);
    }
    cv_rect(4 + (int32_t)((1023u - p) * 232u / 1023u), 104, 2, 14, C_WHITE);   /* the threshold */
    t[0] = 0;
    text_cat(t, "BOUNCES CAUGHT ");
    int_text((int32_t)ui.caught, n);
    text_cat(t, n);
    cv_text(4, 124, &FONT_XS, t, ui.caught ? C_GRAY : C_DIM);
    cv_text(150, 124, &FONT_XS, "PLAY RESETS", C_DIM);
    cv_blit(0, 34);
}

static void draw_keys(void)
{
    uint32_t k, p = light_press(set.light);
    int32_t ty = 46 - (int32_t)((1023u - p) * 40u / 1023u);
    cv_begin(240, 62, C_BLACK);
    for (k = 0; k < NKEYS; k++) {
        int32_t x = 4 + (int32_t)(k * 86u / 10u), h = (int32_t)ui.bar[k];
        int black = (0x54Au >> ((k + 5u) % 12u)) & 1u;   /* key 0 is F */
        uint16_t frame = black ? C_LINE : C_DIM;
        if (!sense_is_analog(k))
            frame = C_LINE;
        cv_rect(x, 6, 7, 40, frame);
        if (h)
            cv_rect(x, 46 - h, 7, h, (ui.held >> k & 1u) ? C_HI : (sense_is_analog(k) ? C_AMB : C_HI));
    }
    cv_rect(4, ty, 176, 1, C_WHITE);                 /* the threshold across the sensed keys */
    cv_text(4, 50, &FONT_XS, "F3", C_GRAY);
    cv_text(168, 50, &FONT_XS, "C5", C_GRAY);
    cv_text(186, 50, &FONT_XS, "ON/OFF", C_DIM);
    cv_blit(0, 178);
}

void app_ui_init(void)
{
    touch_on(1);                             /* the keys' readings on, then our threshold */
    light_apply();
    ui.last_key = -1;
    lcd_fill(0, 0, 240, 240, C_BLACK);
    ui.redraw = ui.redraw_keys = 1;
}

void app_frame(void)
{
    static uint32_t last_msg;
    uint32_t k;
    input();
    speak();
    for (k = 0; k < NKEYS; k++) {            /* the live readings: redraw only what moved */
        uint8_t b = (uint8_t)live_bar(k);
        if (b != ui.bar[k]) {
            ui.bar[k] = b;
            ui.redraw_keys = 1;
        }
    }
    if (ui.held && ui.last_key >= 0)         /* the held key's depth moves */
        ui.redraw = 1;
    if (ui.msg_until != last_msg && plat_ms() >= ui.msg_until) {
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
    if (!strcmp(what, "light"))
        *got = set.light;
    else if (!strcmp(what, "press"))
        *got = sn_cfg.press;
    else if (!strcmp(what, "played"))
        *got = (int)ui.played;
    else if (!strcmp(what, "missed"))
        *got = (int)ui.missed;
    else if (!strcmp(what, "doubles"))
        *got = (int)ui.doubles;
    else if (!strcmp(what, "held"))
        *got = (int)ui.held;
    else if (!strcmp(what, "dirty"))
        *got = set_dirty;
    else if (!strcmp(what, "caught"))
        *got = (int)ui.caught;
    else
        return 0;
    return 1;
}
#endif
