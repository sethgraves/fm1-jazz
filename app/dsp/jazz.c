/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* The ambient jazz engine (jazz.h). Figures in seconds and levels are the browser sketch's, so the two sound alike;
 * the echo and the room are MELLO's (fm1-dream tape/dsp/tape.c). */
#include "jazz.h"
#include "fastmath.h"
#include "plat.h"                        /* PLAT_RAM_CODE, PLAT_FAR */

#if defined PLAT_HOST
#define AJ_POOL
#else
#define AJ_POOL __attribute__((section(".pool")))
#endif

volatile aj_cfg_t aj_cfg = {0.35f, 0.60f, 0.35f, 0.45f, 0.30f, 0.70f, AJ_RHODES, 2};
volatile uint8_t aj_voices;
volatile float aj_peak;
volatile uint32_t aj_limited, aj_shed_n, aj_plucks, aj_perc_hits;

/* ------------------------------------------------------------- helpers --- */
/* What the RAM code (below) uses is always inlined and calls nothing in the flash (plat.h PLAT_RAM_CODE) */
#define AJI static inline __attribute__((always_inline))
#define AJ_RAM static PLAT_RAM_CODE __attribute__((noinline))
AJI float a_abs(float x)
{
    union {
        float f;
        uint32_t u;
    } b;
    b.f = x;
    b.u &= 0x7FFFFFFFu;
    return b.f;
}
AJI float a_max(float a, float b) { return a > b ? a : b; }
AJI float a_clamp(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
AJI float a_sin_pi(float x)                 /* fastmath.h's fm_sin_pi: sin on [-pi, pi], degree 13 */
{
    float x2 = x * x, p;
    p = 1.345176048e-10f;
    p = p * x2 - 2.467706523e-08f;
    p = p * x2 + 2.752946668e-06f;
    p = p * x2 - 1.984015614e-04f;
    p = p * x2 + 8.333310417e-03f;
    p = p * x2 - 1.666666459e-01f;
    p = p * x2 + 9.999999946e-01f;
    return p * x;
}
static uint32_t rng = 0x2545F491u;
AJI uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}
AJI float rndf(void) { return (float)(rnd() >> 8) * (1.0f / 16777216.0f); }   /* 0..1 */
AJI float rnds(void) { return rndf() * 2.0f - 1.0f; }                         /* -1..1 */
/* sine of a phase in [0, 1) */
AJI float sin01(float ph) { return a_sin_pi((ph < 0.5f ? ph : ph - 1.0f) * 6.2831853f); }
/* a cheap sine (a corrected parabola): for modulators and quiet partials */
AJI float psin01(float ph)
{
    float x = ph < 0.5f ? ph : ph - 1.0f, y = 8.0f * x - 16.0f * x * a_abs(x);
    return y * (0.775f + 0.225f * a_abs(y));
}
AJI float tri01(float ph) { return 4.0f * a_abs(ph - 0.5f) - 1.0f; }
AJI float wrap1(float p) { return p >= 1.0f ? p - 1.0f : p < 0.0f ? p + 1.0f : p; }
static float mtof(float m) { return 440.0f * fm_exp2f((m - 69.0f) * (1.0f / 12.0f)); }
/* the per-sample factor of an exponential ramp from a to b over s seconds (Web Audio's exponentialRampToValueAtTime) */
static float ramp_k(float a, float b, float s) { return fm_exp2f(fm_log2f(b / a) / (fm_maxf(s, 0.001f) * AJ_SR)); }
/* the per-sample step toward a target with time constant s (setTargetAtTime) */
static float tau_k(float s) { return 1.0f - fm_exp2f(-1.442695f / (fm_maxf(s, 0.001f) * AJ_SR)); }
static float tanw(float hz) { float w = 3.1415927f * fm_minf(hz, 18000.0f) / AJ_SR; return fm_sinf(w) / fm_cosf(w); }
AJI float blep(float t, float dt)    /* polyBLEP: a saw's step, rounded */
{
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}
/* a state-variable filter (Simper's): g = tan(pi fc / sr), k = 1/Q; low and band out */
typedef struct { float a, b; } svf_t;
AJI void svf(svf_t *s, float x, float g, float k, float *lo, float *bp)
{
    float a1 = 1.0f / (1.0f + g * (g + k)), v3 = x - s->b, v1 = a1 * s->a + g * a1 * v3, v2 = s->b + g * v1;
    s->a = 2.0f * v1 - s->a;
    s->b = 2.0f * v2 - s->b;
    *lo = v2;
    *bp = v1;
}

/* ---------------------------------------------------------- the queue --- */
enum { EV_CHORD = 1, EV_FADE, EV_MEL_ON, EV_MEL_OFF, EV_HARP, EV_PERC };
typedef struct {
    uint8_t type, n, id, voice, restrike, note;
    int8_t bass;
    uint8_t notes[AJ_MAXCH];
    float vel, delay;
    uint16_t pcs;
} ev_t;
#define NQ 32u
static ev_t q[NQ];
static volatile uint32_t q_w, q_r;
static void q_put(const ev_t *e)
{
    uint32_t w = q_w;
    if (w - q_r >= NQ)
        return;
    q[w % NQ] = *e;
    q_w = w + 1u;
}
void aj_chord(const uint8_t *notes, int n, int bass, float vel, int restrike)
{
    ev_t e = {0};
    int i;
    e.type = EV_CHORD;
    e.n = (uint8_t)(n > AJ_MAXCH ? AJ_MAXCH : n);
    for (i = 0; i < e.n; i++)
        e.notes[i] = notes[i];
    e.bass = (int8_t)bass;
    e.vel = vel;
    e.restrike = (uint8_t)restrike;
    q_put(&e);
}
void aj_fade(void)
{
    ev_t e = {0};
    e.type = EV_FADE;
    q_put(&e);
}
void aj_mel_on(int id, int note, int voice, float vel)
{
    ev_t e = {0};
    e.type = EV_MEL_ON;
    e.id = (uint8_t)id;
    e.note = (uint8_t)note;
    e.voice = (uint8_t)voice;
    e.vel = vel;
    q_put(&e);
}
void aj_harp(uint16_t pcs, int root, float scale, float delay_s)
{
    ev_t e = {0};
    e.type = EV_HARP;
    e.pcs = pcs;
    e.bass = (int8_t)root;
    e.vel = scale;
    e.delay = delay_s;
    q_put(&e);
}
void aj_perc(int kind, int on, uint16_t scale)
{
    ev_t e = {0};
    e.type = EV_PERC;
    e.id = (uint8_t)kind;
    e.restrike = (uint8_t)on;
    e.pcs = scale;
    q_put(&e);
}
void aj_mel_off(int id)
{
    ev_t e = {0};
    e.type = EV_MEL_OFF;
    e.id = (uint8_t)id;
    q_put(&e);
}

/* the knobs as the sketch reads them, worked out once a block */
static float k_atk, k_rel;               /* atk(): the attack, s; rel(): the release, s */

/* ------------------------------------------------- the electric piano --- */
/* The sketch's epiano(): a sine carrier phase-modulated by a sine (1 : 1, or 3.5 : 1 for vibes) whose index falls
 * away (the bark of the attack), a tine partial at 7 (9.2) times the note that rings for 0.3 s, and an envelope that
 * swells in over BLOOM's attack and settles to 30 % (12 %) over 5 s (4 s). */
enum { ST_WAIT, ST_ATT, ST_DEC, ST_HOLD, ST_REL, ST_OFF };
#define NEP 16
typedef struct {
    uint8_t st, mel, want_off, id, vib;
    uint32_t wait, n, age, minlen, start;
    float ph, inc, mph, minc, tph, tinc;
    float idx, idx_k, tine, tine_k;
    uint32_t idx_n, tine_n;
    float env, k;                        /* level, its per-sample factor in this stage */
    float pk, sus, dec_s, kdec;         /* kdec: the decay's per-sample factor, from the attack's end */
    uint32_t ndec;
} ep_t;
static ep_t ep[NEP];
static uint32_t vclock;

static ep_t *ep_free(void)
{
    int i, pick = 0;
    float low = 1e9f;
    for (i = 0; i < NEP; i++)
        if (ep[i].st == ST_OFF)
            return &ep[i];
    for (i = 0; i < NEP; i++) {          /* the quietest of those letting go, else the oldest */
        float s = ep[i].st == ST_REL ? ep[i].env : 1.0f + (float)(vclock - ep[i].start) * -1e-6f;
        if (s < low) {
            low = s;
            pick = i;
        }
    }
    return &ep[pick];
}

static void ep_on(int note, float vel, int vibes, int mel, int id, float delay_s, float att)
{
    ep_t *v = ep_free();
    float f = mtof((float)note), r = vibes ? 3.5f : 1.0f, t;
    v->st = delay_s > 0.0f ? ST_WAIT : ST_ATT;
    v->wait = (uint32_t)(delay_s * AJ_SR);
    v->mel = (uint8_t)mel;
    v->vib = (uint8_t)vibes;
    v->id = (uint8_t)id;
    v->want_off = 0;
    v->age = 0;
    v->start = ++vclock;
    v->minlen = (uint32_t)((att + 0.7f) * AJ_SR);
    v->ph = v->mph = v->tph = 0.0f;
    v->inc = f / AJ_SR;
    v->minc = f * r / AJ_SR;
    t = f * (vibes ? 4.0f : 7.0f) / AJ_SR;   /* vibes: the bar's partial two octaves up; Rhodes: the tine */
    v->tinc = t < 0.45f ? t : 0.0f;      /* past Nyquist: no tine */
    /* the index: the sketch's deviation f x 2.4 (1.1) x vel, down to f x 0.12 over 1.8 s (0.5 s), as a PM index */
    v->idx = (vibes ? 0.35f : 2.4f * vel / r);   /* vibes: a soft mallet, about the sketch's 0.31 */
    {
        float end = 0.12f / r;
        if (end > v->idx)
            end = v->idx;
        t = vibes ? 0.5f : 2.2f;          /* the Rhodes' bark a little longer than the sketch's 1.8 s */
        v->idx_k = ramp_k(v->idx + 1e-6f, end + 1e-6f, t);
        v->idx_n = (uint32_t)(t * AJ_SR);
    }
    /* vibes: a real bar rings a strong partial at 4x, and it is what carries on a small speaker (the fundamental,
     * 260..500 Hz, barely does): steady, easing to 40 % over 3 s and staying, not a strike. Rhodes: the tine's ping */
    v->tine = vibes ? 0.5f * vel : 0.11f * vel * (1.0f - 0.6f * aj_cfg.bloom);
    t = vibes ? 3.0f : 0.3f;
    v->tine_k = ramp_k(1.0f, vibes ? 0.4f : 0.0001f, t);
    v->tine_n = (uint32_t)(t * AJ_SR);
    /* vibes: no sting (tuned on the FM-1). The sketch's falls from its peak to 12 %; here it settles to 30 %, as the
     * Rhodes, so it rings as loud as before without jumping out first */
    v->pk = 0.1f * vel * (vibes ? 1.5f : 1.0f);
    v->sus = 0.3f;
    v->dec_s = vibes ? 4.0f : 5.0f;
    /* the attack swells from the key (a capacitor's curve, to 95 % in `att`), not the sketch's exponential ramp,
     * which is near silent for most of a long BLOOM */
    if (vibes && att < 0.08f)            /* vibes never start instantly */
        att = 0.08f;
    v->env = 0.0f;
    v->k = tau_k(fm_maxf(att, 0.004f) * 0.3333f);
    v->n = (uint32_t)(att * AJ_SR) + 1u;
    v->kdec = ramp_k(v->pk * 0.95f, v->pk * v->sus, v->dec_s);   /* the attack ends at 95 % */
    v->ndec = (uint32_t)(v->dec_s * AJ_SR);
}

static void ep_release(ep_t *v, float s)
{
    if (v->st == ST_OFF || v->st == ST_REL)
        return;
    if (v->st == ST_WAIT) {              /* never started */
        v->st = ST_OFF;
        return;
    }
    v->st = ST_REL;                      /* down to -50 dB under a note's peak: past it nothing is heard */
    v->k = ramp_k(fm_maxf(v->env, 0.0003f), 0.0003f, s);
    v->n = (uint32_t)(s * AJ_SR) + 1u;
}

/* a voice over a block, added into out (RAM code: the inner loop of the instrument) */
AJ_RAM void ep_run(ep_t *v, float *out, uint32_t n)
{
    uint32_t i = 0, sn = v->n, idx_n = v->idx_n, tine_n = v->tine_n;
    float env = v->env, k = v->k, ph = v->ph, mph = v->mph, tph = v->tph, idx = v->idx, tine = v->tine;
    const float inc = v->inc, minc = v->minc, tinc = v->tinc, idx_k = v->idx_k, tine_k = v->tine_k, pk = v->pk;
    uint8_t st = v->st;
    if (st == ST_WAIT) {                 /* a chord's later notes start a little after the first */
        if (v->wait >= n) {
            v->wait -= n;
            return;
        }
        i = v->wait;
        v->wait = 0;
        st = ST_ATT;
    }
    v->age += n - i;
    for (; i < n; i++) {
        float p, x;
        if (st == ST_ATT)
            env += (pk - env) * k;
        else
            env *= k;
        if (sn && !--sn) {               /* the stage's end */
            if (st == ST_ATT) {
                st = ST_DEC;
                k = v->kdec;
                sn = v->ndec;
            } else if (st == ST_DEC) {
                st = ST_HOLD;
                k = 1.0f;
            } else if (st == ST_REL) {
                st = ST_OFF;
                break;
            }
        }
        if (idx_n) {
            idx *= idx_k;
            idx_n--;
        }
        ph = wrap1(ph + inc);
        mph = wrap1(mph + minc);
        p = wrap1(ph + idx * 0.15915494f * psin01(mph));
        x = sin01(p);
        if (tinc > 0.0f && tine > 0.00005f) {   /* the partial: fading over its time, then held where it got */
            tph = wrap1(tph + tinc);
            x += psin01(tph) * tine;
            if (tine_n) {
                tine *= tine_k;
                tine_n--;
            }
        }
        out[i] += x * env;
    }
    v->st = st;
    v->env = env;
    v->k = k;
    v->n = sn;
    v->ph = ph;
    v->mph = mph;
    v->tph = tph;
    v->idx = idx;
    v->idx_n = idx_n;
    v->tine = tine;
    v->tine_n = tine_n;
}

/* ------------------------------------------------------------- breath --- */
/* The sketch's breath(): a saw through a low-pass that opens as the note speaks, a sine body, a harmonizer shadow an
 * octave and a fifth below (triangles), breath noise in a band at the octave; every pitched part scooping up from
 * 140 cents flat, a vibrato that fades in over 1.4 s, so only held notes get it. */
#define NBR 4
typedef struct {
    uint8_t st, want_off, id;
    uint32_t age, minlen, start, n;
    float f, det, vph, inc;              /* inc: the pitch's ratio now, per sample (base 1) */
    float ps, pb, p1, p2;
    svf_t lp, bp;
    float lp_hz, lp_end, lp_step, glp, gbp, nz, nz_k;
    uint32_t nz_n;
    float env, k, pk;
    uint8_t nz_st;
} br_t;
static br_t br[NBR];

static void br_on(int note, float vel, int id)
{
    int i, pick = 0;
    uint32_t old = 0xFFFFFFFFu;
    br_t *v;
    float a = 0.05f + k_atk * 0.35f;     /* quicker than the sketch's .12 + atk x .8 (tuned on the FM-1) */
    for (i = 0; i < NBR; i++) {
        if (br[i].st == ST_OFF) {
            pick = i;
            break;
        }
        if (br[i].start < old) {
            old = br[i].start;
            pick = i;
        }
    }
    v = &br[pick];
    v->st = ST_ATT;
    v->want_off = 0;
    v->id = (uint8_t)id;
    v->age = 0;
    v->start = ++vclock;
    v->minlen = (uint32_t)((a + 0.7f) * AJ_SR);
    v->f = mtof((float)note);
    v->det = -140.0f;
    v->vph = 0.0f;
    v->inc = fm_exp2f(-140.0f / 1200.0f);
    v->ps = v->pb = v->p1 = v->p2 = 0.0f;
    v->lp.a = v->lp.b = v->bp.a = v->bp.b = 0.0f;
    v->lp_hz = v->f * 1.2f;
    v->lp_end = v->f * (2.2f + vel * 2.0f);
    v->lp_step = (v->lp_end - v->lp_hz) / ((a + 0.2f) * AJ_SR);
    v->glp = tanw(v->lp_hz);
    v->gbp = tanw(v->f * 2.0f);
    v->nz = 0.0001f;
    v->nz_st = 0;
    v->nz_k = ramp_k(0.0001f, 0.9f, 0.06f);
    v->nz_n = (uint32_t)(0.06f * AJ_SR);
    v->pk = 0.09f * vel;
    v->env = 0.0f;                       /* swelling from the key, as the pianos */
    v->k = tau_k(a * 0.3333f);
    v->n = (uint32_t)(a * AJ_SR) + 1u;
}

static void br_release(br_t *v)
{
    float s = 0.9f + aj_cfg.space * 2.2f;
    if (v->st == ST_OFF || v->st == ST_REL)
        return;
    v->st = ST_REL;
    v->k = ramp_k(fm_maxf(v->env, 0.0001f), 0.0001f, s);
    v->n = (uint32_t)(s * AJ_SR) + 1u;
}

/* once a block: the scoop, the vibrato, the filter's cutoff; returns the pitch ratio to glide to */
static float br_block(br_t *v, float dt, float k_scoop)
{
    float vib;
    if ((float)v->age > 0.02f * AJ_SR)
        v->det += (0.0f - v->det) * k_scoop;
    v->vph = wrap1(v->vph + 4.6f * dt);
    if (v->lp_hz < v->lp_end) {          /* the filter opens as the note speaks (linear, as the sketch's) */
        v->lp_hz = fm_minf(v->lp_hz + v->lp_step * dt * AJ_SR, v->lp_end);
        v->glp = tanw(v->lp_hz);
    }
    vib = fm_minf((float)v->age / (1.4f * AJ_SR), 1.0f) * 14.0f;
    return fm_exp2f((v->det + vib * sin01(v->vph)) * (1.0f / 1200.0f));
}

static float br_nz_k2;                   /* the breath's settle: .9 to .35 over .44 s */
static uint32_t br_nz_n2;
AJ_RAM void br_run(br_t *v, float *out, uint32_t n, float ratio_step, float k_sus)
{
    uint32_t i, sn = v->n, nz_n = v->nz_n;
    float env = v->env, k = v->k, inc = v->inc, ps = v->ps, pb = v->pb, p1 = v->p1, p2 = v->p2, nz = v->nz,
          nz_k = v->nz_k;
    const float pk = v->pk, f = v->f, glp = v->glp, gbp = v->gbp;
    uint8_t st = v->st, nz_st = v->nz_st;
    v->age += n;
    for (i = 0; i < n; i++) {
        float x, lo, bp, dt, s;
        /* the envelope: up over the attack, then easing to 75 % (setTarget, 1.5 s), or letting go */
        if (st == ST_ATT) {
            env += (pk - env) * k;
            if (!--sn)
                st = ST_HOLD;
        } else if (st == ST_HOLD) {
            env += (pk * 0.75f - env) * k_sus;
        } else if (st == ST_REL) {
            env *= k;
            if (!--sn) {
                st = ST_OFF;
                break;
            }
        }
        inc += ratio_step;
        dt = f * inc * (1.0f / AJ_SR);
        ps = wrap1(ps + dt);
        pb = wrap1(pb + dt);
        p1 = wrap1(p1 + dt * 0.5f);
        p2 = wrap1(p2 + dt * 0.6666667f);
        s = 2.0f * ps - 1.0f - blep(ps, dt);
        svf(&v->lp, s, glp, 1.4142f, &lo, &bp);
        x = lo * 0.45f + sin01(pb) * 0.7f + tri01(p1) * 0.22f + tri01(p2) * 0.12f;
        /* the breath: noise in a band (Q 6) at the octave, puffing in, then settling */
        if (nz_n) {
            nz *= nz_k;
            if (!--nz_n && !nz_st) {
                nz_st = 1;
                nz_k = br_nz_k2;
                nz_n = br_nz_n2;
            }
        }
        svf(&v->bp, rnds(), gbp, 0.16667f, &lo, &bp);
        x += bp * 0.16667f * nz;
        out[i] += x * env;
    }
    v->st = st;
    v->n = sn;
    v->env = env;
    v->k = k;
    v->inc = inc;
    v->ps = ps;
    v->pb = pb;
    v->p1 = p1;
    v->p2 = p2;
    v->nz = nz;
    v->nz_k = nz_k;
    v->nz_n = nz_n;
    v->nz_st = nz_st;
}

/* ------------------------------------------------------- pad and bass --- */
/* the sketch's pad(): two triangles per chord note, 7 cents either side, through a 1.1 kHz low-pass, swelling in;
 * HAZE its level (here it follows the knob live). bass(): a sine and a quiet triangle on the root. */
#define NPAD 3
typedef struct {
    uint8_t st, n;
    uint32_t cnt;
    float ph[2 * AJ_MAXCH], inc[2 * AJ_MAXCH];
    svf_t lp;
    float env, k;
} pad_t;
static pad_t pad[NPAD];
typedef struct {
    uint8_t st;
    uint32_t cnt;
    float ph, inc, env, k;
} bass_t;
static bass_t bass[NPAD];
static float g_pad;

static void pad_on(const uint8_t *notes, int n, float s_att)
{
    int i, pick = 0;
    pad_t *p;
    for (i = 0; i < NPAD; i++)
        if (pad[i].st == ST_OFF) {
            pick = i;
            break;
        } else if (pad[i].st == ST_REL && (pad[pick].st != ST_REL || pad[i].env < pad[pick].env)) {
            pick = i;
        }
    p = &pad[pick];
    p->n = (uint8_t)n;
    for (i = 0; i < n; i++) {
        float f = mtof((float)notes[i]);
        p->inc[2 * i] = f * fm_exp2f(-7.0f / 1200.0f) / AJ_SR;
        p->inc[2 * i + 1] = f * fm_exp2f(7.0f / 1200.0f) / AJ_SR;
        p->ph[2 * i] = rndf();
        p->ph[2 * i + 1] = rndf();
    }
    p->lp.a = p->lp.b = 0.0f;
    p->st = ST_ATT;
    p->env = 0.0f;                       /* swelling from the key */
    p->k = tau_k(s_att * 0.3333f);
    p->cnt = (uint32_t)(s_att * AJ_SR);
}
static void bass_on(int note, float s_att)
{
    int i, pick = 0;
    for (i = 0; i < NPAD; i++)
        if (bass[i].st == ST_OFF) {
            pick = i;
            break;
        } else if (bass[i].st == ST_REL && (bass[pick].st != ST_REL || bass[i].env < bass[pick].env)) {
            pick = i;
        }
    bass[pick].st = ST_ATT;
    bass[pick].ph = 0.0f;
    bass[pick].inc = mtof((float)note) / AJ_SR;
    bass[pick].env = 0.0f;               /* 0..1, x 0.2 at the output */
    bass[pick].k = tau_k(s_att * 0.3333f);
    bass[pick].cnt = (uint32_t)(s_att * AJ_SR);
}
static void pb_release(uint8_t *st, float *env, float *k, uint32_t *cnt, float s, float floor)
{
    if (*st == ST_OFF || *st == ST_REL)
        return;
    *st = ST_REL;
    *k = ramp_k(fm_maxf(*env, floor), floor, s);
    *cnt = (uint32_t)(s * AJ_SR) + 1u;
}
/* the attack swells toward 1, the release falls; a stage that ran out: the attack holds, the release ends */
AJI void pb_step(uint8_t *st, float *env, float *k, uint32_t *cnt)
{
    if (*st == ST_ATT)
        *env += (1.0f - *env) * *k;
    else
        *env *= *k;
    if (*cnt && !--*cnt) {
        if (*st == ST_ATT) {
            *st = ST_HOLD;
            *k = 1.0f;
        } else if (*st == ST_REL) {
            *st = ST_OFF;
        }
    }
}

AJ_RAM void pad_run(pad_t *p, float *out, uint32_t n, float g)
{
    uint32_t i;
    int j, nn = 2 * p->n;
    float lo, bp;
    for (i = 0; i < n && p->st != ST_OFF; i++) {
        float s = 0.0f;
        for (j = 0; j < nn; j++) {
            p->ph[j] = wrap1(p->ph[j] + p->inc[j]);
            s += tri01(p->ph[j]);
        }
        svf(&p->lp, s, 0.0796f, 1.4142f, &lo, &bp);   /* tan(pi 1100 / 44100) */
        pb_step(&p->st, &p->env, &p->k, &p->cnt);
        out[i] += lo * p->env * g;
    }
}
AJ_RAM void bass_run(bass_t *b, float *out, uint32_t n)
{
    uint32_t i;
    float ph = b->ph;
    for (i = 0; i < n && b->st != ST_OFF; i++) {
        ph = wrap1(ph + b->inc);
        pb_step(&b->st, &b->env, &b->k, &b->cnt);
        out[i] += (sin01(ph) + 0.25f * tri01(ph)) * b->env * 0.2f;
    }
    b->ph = ph;
}

/* -------------------------------------------------------------- drone --- */
/* The sketch's buildDrone(): four saws (the root twice, 4 cents either side, the fifth, the octave 3 cents up) two
 * octaves under middle C, through a resonant low-pass at 520 Hz that drifts by 260 Hz over 14 s. A new key fades the
 * old drone out (0.8 s) and the new one in (1.5 s). */
typedef struct {
    float ph[4], inc[4], g, gt;
    svf_t lp;
    uint8_t on, root;
} drone_t;
static drone_t drn[2];
static int drn_cur = -1;
static float drn_lfo, g_drone;

static void drone_start(int root)
{
    static const float DET[4] = {-4.0f, 4.0f, 0.0f, 3.0f}, SEMI[4] = {0.0f, 0.0f, 7.0f, 12.0f};
    int i, nx = drn_cur < 0 ? 0 : 1 - drn_cur;
    drone_t *d = &drn[nx];
    if (drn_cur >= 0)
        drn[drn_cur].gt = 0.0f;
    for (i = 0; i < 4; i++) {
        d->inc[i] = mtof(36.0f + (float)root + SEMI[i] + DET[i] * 0.01f) / AJ_SR;
        d->ph[i] = rndf();
    }
    d->lp.a = d->lp.b = 0.0f;
    d->g = 0.0f;
    d->gt = 1.0f;
    d->on = 1;
    d->root = (uint8_t)root;
    drn_cur = nx;
}

AJ_RAM void drone_run(drone_t *dr, float *out, uint32_t n, float g_lp)
{
    uint32_t i;
    int j;
    float lo, bp;
    for (i = 0; i < n; i++) {
        float s = 0.0f;
        dr->g += (dr->gt - dr->g) * (dr->gt > 0.5f ? 0.0000151f : 0.0000283f);   /* in 1.5 s, out 0.8 s */
        if (dr->gt < 0.5f && dr->g < 0.0005f) {
            dr->on = 0;
            return;
        }
        for (j = 0; j < 4; j++) {
            dr->ph[j] = wrap1(dr->ph[j] + dr->inc[j]);
            s += 2.0f * dr->ph[j] - 1.0f - blep(dr->ph[j], dr->inc[j]);
        }
        svf(&dr->lp, s, g_lp, 0.7071f, &lo, &bp);   /* Web Audio's Q 3 (dB): about Q 1.4 */
        out[i] += lo * dr->g;
    }
}

/* ------------------------------------------------- the echo (MELLO's) --- */
/* A feedback echo: 16-bit at 14.7 kHz, each repeat darker (2.2 kHz) */
#define EN 16384u
#define EDIV 3u
static int16_t ebuf[EN] AJ_POOL;
static uint32_t ew, esub;
static float eacc, eold, enew, ed = 7644.0f, elp, ehp;

AJI float echo_tick(float in, float time_s, float fb, float a_tone)
{
    float t;
    eacc += in;
    if (++esub >= EDIV) {
        float x = eacc * (1.0f / (float)EDIV), p, f, y, target = a_clamp(time_s, 0.05f, 1.1f) * (AJ_SR / EDIV);
        int32_t i;
        esub = 0;
        eacc = 0.0f;
        ed += (target - ed) * 0.0004f;
        p = (float)ew - ed;
        if (p < 0.0f)
            p += (float)EN;
        i = (int32_t)p;
        f = p - (float)i;
        {
            float a = (float)ebuf[(uint32_t)i & (EN - 1u)], b = (float)ebuf[(uint32_t)(i + 1) & (EN - 1u)];
            y = (a + (b - a) * f) * (1.0f / 32767.0f);
        }
        elp += (y - elp) * a_tone;
        ehp += (elp - ehp) * 0.01f;
        y = elp - ehp;
        ebuf[ew] = (int16_t)(a_clamp(x + y * fb, -1.0f, 1.0f) * 32767.0f);
        ew = (ew + 1u) & (EN - 1u);
        eold = enew;
        enew = y;
    }
    t = (float)esub * (1.0f / (float)EDIV);
    return eold + (enew - eold) * t;
}

/* ------------------------------------------------- the room (MELLO's) --- */
/* four delay lines mixed by a Hadamard matrix (an FDN), 16-bit, two diffusers in front; longer and darker than
 * MELLO's, after the sketch's 7 s hall */
#define RV_SCALE 16384.0f
static const uint16_t RV_LEN[4] = {1693, 2029, 2459, 2879};
static int16_t rv_buf[1693 + 2029 + 2459 + 2879] AJ_POOL;
static int16_t *rv_line[4];
static uint32_t rv_pos[4];
static float rv_lp[4], ap1[142], ap2[379], ap3[557];
static uint32_t ap1_p, ap2_p, ap3_p;

AJI float allpass(float *b, uint32_t len, uint32_t *p, float x, float g)
{
    float d = b[*p], y = d - g * x;
    b[*p] = x + g * y;
    if (++*p >= len)
        *p = 0;
    return y;
}

AJI void room(float in, float fb, float damp, float *l, float *r)
{
    float o[4], m[4];
    int i;
    in = allpass(ap1, 142, &ap1_p, in, 0.6f);
    in = allpass(ap2, 379, &ap2_p, in, 0.6f);
    in = allpass(ap3, 557, &ap3_p, in, 0.5f);
    for (i = 0; i < 4; i++)
        o[i] = (float)rv_line[i][rv_pos[i]] * (1.0f / RV_SCALE);
    m[0] = 0.5f * (o[0] + o[1] + o[2] + o[3]);
    m[1] = 0.5f * (o[0] - o[1] + o[2] - o[3]);
    m[2] = 0.5f * (o[0] + o[1] - o[2] - o[3]);
    m[3] = 0.5f * (o[0] - o[1] - o[2] + o[3]);
    for (i = 0; i < 4; i++) {
        float v;
        rv_lp[i] += (m[i] * fb - rv_lp[i]) * damp;
        v = a_clamp(rv_lp[i] + in * 0.5f, -1.9f, 1.9f);
        rv_line[i][rv_pos[i]] = (int16_t)(v * RV_SCALE);
        if (++rv_pos[i] >= RV_LEN[i])
            rv_pos[i] = 0;
    }
    *l = o[0] + 0.6f * o[2];
    *r = o[1] + 0.6f * o[3];
}

/* ---------------------------------------------------- the tape's wow --- */
#define DL 2048u
static int16_t tape_l[DL] AJ_POOL, tape_r[DL] AJ_POOL;
static uint32_t tw;
AJI float tape_read(const int16_t *t, float d)
{
    float p = (float)tw - d, f;
    int32_t i;
    if (p < 0.0f)
        p += (float)DL;
    i = (int32_t)p;
    f = p - (float)i;
    {
        float a = (float)t[i & (DL - 1u)], b = (float)t[(i + 1) & (DL - 1u)];
        return (a + (b - a) * f) * (1.0f / 16383.0f);
    }
}

/* --------------------------------------------------------------- harp --- */
/* The sketch's harpRun(): Karplus-Strong strings (a noise burst, the finger, round a loop that filters itself, the
 * string), here played live and tuned to the cent (the sketch's rounded its loops: up to 20 cents out up high). Each
 * pluck panned by its pitch, low left to high right; then a wooden body (+5 dB at 230 Hz) and 4.2 kHz. */
#define NSTR 24
#define SLEN 512u                        /* the lowest string, G2 (98 Hz): 450 samples round */
typedef struct {
    int16_t buf[SLEN];
    float p, rho, gl, gr;                /* the loop's length (samples, less the averager's half); its loss a pass;
                                          * the pan's gains */
    uint32_t w, life;
    uint8_t on;
} str_t;
static str_t str[NSTR];
typedef struct {
    uint32_t at;                         /* the sample it's due */
    uint8_t note;
    float lvl, pan;
} pluck_t;
#define NPL 48
static pluck_t pls[NPL];
static int npl;
static uint32_t s_clock;

static void string_start(int note, float lvl, float pan)
{
    int i, pick = 0;
    uint32_t n, least = 0xFFFFFFFFu;
    str_t *s;
    float f, lp = 0.0f, ang;
    for (i = 0; i < NSTR; i++) {         /* a free string, or the one nearest its end */
        if (!str[i].on) {
            pick = i;
            break;
        }
        if (str[i].life < least) {
            least = str[i].life;
            pick = i;
        }
    }
    s = &str[pick];
    f = mtof((float)note + (rndf() - 0.5f) * 0.06f);   /* +-3 cents */
    s->p = fm_minf(AJ_SR / f - 0.5f, (float)SLEN - 4.0f);
    s->rho = fm_exp2f(fm_log2f(0.001f) / (f * 4.2f));
    n = (uint32_t)s->p + 1u;
    for (i = 0; i < (int)SLEN; i++)
        s->buf[i] = 0;
    for (i = 0; i < (int)n; i++) {       /* the finger: noise, a little dulled */
        lp += 0.55f * (rnds() - lp);
        s->buf[i] = (int16_t)(fm_clampf(lp * 1.8f, -1.0f, 1.0f) * 16000.0f);
    }
    s->w = n;
    ang = (fm_clampf(pan, -1.0f, 1.0f) + 1.0f) * 0.78539816f;
    s->gl = lvl * 1.6f * fm_cosf(ang) * (1.0f / 16000.0f);
    s->gr = lvl * 1.6f * fm_sinf(ang) * (1.0f / 16000.0f);
    s->life = (uint32_t)(4.5f * AJ_SR);
    s->on = 1;
    aj_plucks++;
}

/* The harp's gestures: a harpist playing along doesn't sweep the same way twice. Each sweep picks one (never the
 * last one again) and varies it: where it starts, how far, how fast, the shape of its timing and its dynamics. */
enum { G_UP, G_DOWN, G_ROLL, G_WAVE, G_BROKEN, G_ANSWER, G_HIGH, NG };
static const uint8_t G_WEIGHT[NG] = {24, 12, 15, 10, 15, 13, 11};
static int g_last = -1;

static void pluck_at(int m, float t, float lvl)
{
    pluck_t *p;
    if (npl >= NPL)
        return;
    p = &pls[npl++];
    p->at = s_clock + (uint32_t)(fm_maxf(t, 0.0f) * AJ_SR);
    p->note = (uint8_t)m;
    p->lvl = lvl * (0.8f + 0.25f * rndf());
    p->pan = fm_clampf((float)(m - 62) / 30.0f + (rndf() - 0.5f) * 0.3f, -0.8f, 0.8f);
}

/* a run over notes[0..n): t0 on, lasting dur, its timing bent by curve (> 1 slows as it goes, < 1 rushes), loose
 * by jit; its level from l0 to l1; skip: the chance a note is passed over */
static void run(const int *notes, int n, float t0, float dur, float curve, float jit, float l0, float l1, float skip)
{
    int i;
    for (i = 0; i < n; i++) {
        float u = n > 1 ? (float)i / (float)(n - 1) : 0.0f;
        if (i > 0 && i < n - 1 && rndf() < skip)
            continue;
        pluck_at(notes[i], t0 + dur * fm_powf(u, curve) + (rndf() - 0.5f) * jit, l0 + (l1 - l0) * u);
    }
}

static void harp_sweep(uint16_t pcs, int root, float scale, float delay)
{
    int all[40], n = 0, base = 36 + root, o, x, i, g, w = 0, sel[40], k;
    float lvl = 0.088f * scale * (0.85f + 0.3f * rndf());
    if (base < 43)                       /* the root from G2 to F#3 (the sketch's 43 + root put it a fifth off) */
        base += 12;
    for (o = 0; o < 4; o++)              /* the chord's tones, G2..F#3 up two and a half octaves */
        for (x = 0; x < 12; x++)
            if ((pcs >> x) & 1u) {
                int m = base + x + 12 * o;
                if (m <= base + 31 && n < 40)
                    all[n++] = m;
            }
    for (i = 0; i < 40; i++)
        all[i] = i < n ? all[i] : all[n - 1];
    for (g = 0; g < NG; g++)             /* the gesture: weighted, never the last one again */
        w += g == g_last ? 0 : G_WEIGHT[g];
    {
        int r = (int)(rndf() * (float)w);
        for (g = 0; g < NG; g++) {
            if (g == g_last)
                continue;
            if (r < G_WEIGHT[g])
                break;
            r -= G_WEIGHT[g];
        }
        if (g >= NG)
            g = G_UP;
    }
    g_last = g;
    switch (g) {
    case G_UP:
    case G_DOWN: {                       /* a glissando: some stretch of the range, any speed and shape */
        int lo = (int)(rndf() * (float)n * 0.35f), hi = n - (int)(rndf() * (float)n * 0.3f);
        k = 0;
        if (hi - lo < 4)
            lo = 0, hi = n;
        for (i = lo; i < hi; i++)
            sel[k++] = g == G_UP ? all[i] : all[hi - 1 - (i - lo)];
        run(sel, k, delay, 0.8f + rndf() * 1.6f, 0.75f + rndf() * 0.9f, 0.02f + rndf() * 0.04f,
            lvl * (rndf() < 0.5f ? 1.0f : 0.7f), lvl * (rndf() < 0.5f ? 1.0f : 0.65f), 0.12f);
        break;
    }
    case G_ROLL: {                       /* a chord rolled, one octave in the middle */
        int lo = n / 3 + (int)(rndf() * 2.0f);
        k = 0;
        for (i = lo; i < n && all[i] < all[lo] + 12; i++)
            sel[k++] = all[i];
        run(sel, k, delay, 0.12f + rndf() * 0.3f, 1.0f, 0.015f, lvl * 0.9f, lvl, 0.0f);
        break;
    }
    case G_WAVE: {                       /* up, and back down a different way */
        int lo = (int)(rndf() * (float)n * 0.25f), top = n - 1 - (int)(rndf() * 3.0f), back;
        float d1 = 0.6f + rndf() * 0.8f;
        k = 0;
        for (i = lo; i <= top; i++)
            sel[k++] = all[i];
        run(sel, k, delay, d1, 1.1f, 0.03f, lvl * 0.75f, lvl, 0.1f);
        k = 0;
        back = top - 1 - (int)(rndf() * 2.0f);
        for (i = back; i >= lo + (n / 4); i--)
            sel[k++] = all[i];
        run(sel, k, delay + d1 + 0.08f + rndf() * 0.2f, 0.5f + rndf() * 0.9f, 0.9f, 0.04f, lvl * 0.85f, lvl * 0.5f,
            0.2f);
        break;
    }
    case G_BROKEN: {                     /* a few tones, unevenly, as if picked out */
        int cnt = 3 + (int)(rndf() * 3.0f), at = n / 3 + (int)(rndf() * (float)(n / 3));
        float t = delay;
        for (i = 0; i < cnt; i++) {
            at += (rndf() < 0.7f ? 1 : -1) * (1 + (int)(rndf() * 2.0f));
            at = at < 0 ? 1 : at >= n ? n - 2 : at;
            pluck_at(all[at], t, lvl * (0.75f + 0.25f * rndf()));
            t += 0.15f + rndf() * 0.4f;
        }
        break;
    }
    case G_ANSWER: {                     /* a low root, a breath, then a short roll up high */
        int lo = n - 4 - (int)(rndf() * 3.0f);
        pluck_at(all[0], delay, lvl * 1.1f);
        k = 0;
        for (i = lo < 1 ? 1 : lo; i < n && k < 5; i++)
            sel[k++] = all[i];
        run(sel, k, delay + 0.3f + rndf() * 0.4f, 0.15f + rndf() * 0.35f, 1.0f, 0.02f, lvl * 0.8f, lvl * 0.7f, 0.0f);
        break;
    }
    default: {                           /* a short glissando in the top octave, either way */
        int lo = n - 5 - (int)(rndf() * 4.0f), up = rndf() < 0.6f;
        k = 0;
        if (lo < 0)
            lo = 0;
        for (i = lo; i < n; i++)
            sel[k++] = up ? all[i] : all[n - 1 - (i - lo)];
        run(sel, k, delay, 0.3f + rndf() * 0.5f, 1.2f, 0.02f, lvl * 0.8f, lvl * 0.6f, 0.1f);
        break;
    }
    }
}

AJ_RAM void str_run(str_t *s, float *bl, float *br, uint32_t n)
{
    uint32_t i, w = s->w;
    const float p = s->p, rho = s->rho * 0.5f, gl = s->gl, gr = s->gr;
    int16_t *b = s->buf;
    for (i = 0; i < n; i++) {
        float x = (float)w - p, fr, y;
        int32_t ri;
        if (x < 1.0f)
            x += (float)SLEN;
        ri = (int32_t)x;
        fr = x - (float)ri;
        {   /* the loop read at p and p + 1 behind, averaged: the string's own low-pass */
            float a0 = (float)b[(uint32_t)(ri - 1) & (SLEN - 1u)], a1 = (float)b[(uint32_t)ri & (SLEN - 1u)],
                  a2 = (float)b[(uint32_t)(ri + 1) & (SLEN - 1u)];
            y = rho * (a1 + (a2 - a1) * fr + a0 + (a1 - a0) * fr);
        }
        b[w] = (int16_t)y;
        w = (w + 1u) & (SLEN - 1u);
        bl[i] += y * gl;
        br[i] += y * gr;
    }
    s->w = w;
    if (s->life > n)
        s->life -= n;
    else
        s->on = 0;
}

/* --------------------------------------------------------- percussion --- */
/* Hand percussion, played from the melody side's black keys (after Carlos Nino): a shaker that shakes while its key is
 * held, wind chimes tuned to the mood, a finger cymbal, a frame drum low and high, a rainstick. Every sound is a few
 * ringing partials (a modal voice) or a band of noise; they are set back in the space in the effects (softened, a
 * pre-delayed room, the tape echo). Levels and partials from the previews (2026-12-02). */
#define NPV 24
typedef struct {
    uint8_t on, np;                      /* np: partials (0: noise only) */
    float ph[4], inc[4], amp[4], k[4];   /* the partials: phase, step, level, per-sample decay */
    float inc_to, glide;                 /* the first partial glides to inc_to (a drum's pitch falling) */
    svf_t bp;
    float g, kq, nz, nk;                 /* the noise: band, width, level, decay */
    float gl, gr;
    uint32_t life;
} pv_t;
static pv_t pv[NPV];
typedef struct {
    uint32_t at;
    uint8_t kind;
    float f, lvl, pan;
} pev_t;
#define NPE 64
static pev_t pev[NPE];
static int npe;
enum { PH_SHAKE, PH_CHIME, PH_TING, PH_DRUM, PH_TAK, PH_GRAIN };
static struct {                          /* the shaker held: a loose sixteenth pulse at 84 bpm, swelling in */
    uint8_t on;
    uint32_t next, i;
    float sw;
} shk;
static struct {
    uint32_t t0, len;                    /* the rainstick falling: when it started, how long (samples, 0: not) */
} rain;
static uint16_t perc_scale;              /* the mood's pitch classes, for the chimes */

static pv_t *pv_get(void)
{
    int i, pick = 0;
    uint32_t least = 0xFFFFFFFFu;
    for (i = 0; i < NPV; i++) {
        if (!pv[i].on)
            return &pv[i];
        if (pv[i].life < least) {
            least = pv[i].life;
            pick = i;
        }
    }
    return &pv[pick];
}
static void pv_pan(pv_t *v, float pan)
{
    float ang = (fm_clampf(pan, -1.0f, 1.0f) + 1.0f) * 0.78539816f;
    v->gl = fm_cosf(ang);
    v->gr = fm_sinf(ang);
}
/* a modal voice: n partials at f x ratio, each its own level and ring (s, to -60 dB) */
static pv_t *pv_modal(float f, const float *ratio, const float *amp, const float *ring, int n, float lvl, float pan)
{
    pv_t *v = pv_get();
    int i;
    float longest = 0.0f;
    v->np = 0;
    for (i = 0; i < n; i++) {
        float fi = f * ratio[i] * (1.0f + (rndf() - 0.5f) * 0.002f);
        if (fi > 16000.0f)
            continue;
        v->ph[v->np] = 0.0f;
        v->inc[v->np] = fi / AJ_SR;
        v->amp[v->np] = amp[i] * lvl;
        v->k[v->np] = fm_exp2f(-9.966f / (ring[i] * 2.0f * AJ_SR));   /* -60 dB over ring x 2 (Web Audio's e-folds) */
        longest = fm_maxf(longest, ring[i]);
        v->np++;
    }
    v->inc_to = v->inc[0];
    v->glide = 0.0f;
    v->nz = 0.0f;
    v->nk = 0.0f;
    pv_pan(v, pan);
    v->life = (uint32_t)(longest * 2.2f * AJ_SR);
    v->on = 1;
    return v;
}
/* a band of noise: a shaker's seeds, a drum's slap, centred on fc, ring s */
static void pv_noise(pv_t *v, float fc, float q, float ring, float lvl)
{
    v->bp.a = v->bp.b = 0.0f;
    v->g = tanw(fc);
    v->kq = 1.0f / q;
    v->nz = lvl;
    v->nk = fm_exp2f(-9.966f / (ring * 2.0f * AJ_SR));
    if ((uint32_t)(ring * 2.2f * AJ_SR) > v->life)
        v->life = (uint32_t)(ring * 2.2f * AJ_SR);
}

static void perc_hit(int kind, float f, float lvl, float pan)
{
    aj_perc_hits++;
    static const float CH_R[4] = {1.0f, 2.76f, 5.40f, 8.93f}, CH_A[4] = {0.5f, 0.25f, 0.12f, 0.06f},
                       CH_T[4] = {3.2f, 1.6f, 0.8f, 0.4f};
    static const float TG_R[4] = {1.0f, 1.59f, 2.14f, 2.82f}, TG_A[4] = {0.5f, 0.3f, 0.2f, 0.12f},
                       TG_T[4] = {3.5f, 2.2f, 1.4f, 0.9f};
    static const float ONE[1] = {1.0f};
    pv_t *v;
    switch (kind) {
    case PH_SHAKE:                       /* seeds: a wide band round 7 kHz, 18 ms */
        v = pv_modal(100.0f, ONE, ONE, ONE, 0, 0.0f, pan);
        v->life = 0;
        pv_noise(v, 7000.0f, 0.8f, 0.018f, lvl * 1.4f);
        break;
    case PH_CHIME:                       /* a tube of a wind chime */
        pv_modal(f, CH_R, CH_A, CH_T, 4, lvl, pan);
        break;
    case PH_TING:                        /* a finger cymbal */
        pv_modal(2100.0f + rndf() * 400.0f, TG_R, TG_A, TG_T, 4, lvl, pan);
        break;
    case PH_DRUM:                        /* a frame drum: its skin falling from 118 Hz to 78, and the fingers' slap */
    case PH_TAK: {
        int hi = kind == PH_TAK;
        float ring[1] = {hi ? 0.12f : 0.28f};
        v = pv_modal(hi ? 190.0f : 78.0f, ONE, ONE, ring, 1, lvl, pan);
        v->inc[0] = (hi ? 260.0f : 118.0f) / AJ_SR;
        v->glide = 1.0f / (0.05f * AJ_SR);
        pv_noise(v, hi ? 3000.0f : 1200.0f, 0.5f, hi ? 0.012f : 0.02f, lvl * (hi ? 0.3f : 0.15f));
        break;
    }
    default: {                           /* a rainstick's seed: a click, 2..6 ms, 2.5..7 kHz */
        float ring[1] = {0.001f + rndf() * 0.0015f};
        pv_modal(f, ONE, ONE, ring, 1, lvl, pan);
        break;
    }
    }
}

static void pev_add(uint32_t at, int kind, float f, float lvl, float pan)
{
    pev_t *e;
    if (npe >= NPE)
        return;
    e = &pev[npe++];
    e->at = at;
    e->kind = (uint8_t)kind;
    e->f = f;
    e->lvl = lvl;
    e->pan = pan;
}

/* a key: on (held) or off; only the shaker cares about off */
static void perc_key(int kind, int on)
{
    uint32_t t = s_clock;
    int i;
    if (kind == AJ_SHAKER) {
        shk.on = (uint8_t)on;
        if (on) {
            shk.next = t;
            shk.i = 0;
            shk.sw = 0.15f;
        }
        return;
    }
    if (!on)
        return;
    switch (kind) {
    case AJ_CHIMES: {                    /* a gust: 3..6 tubes, unevenly, from the mood's notes two octaves up */
        int notes[24], n = 0, m;
        float at = 0.0f;
        for (m = 84; m < 99; m++)
            if ((perc_scale >> (m % 12)) & 1u)
                notes[n++] = m;
        if (!n)
            break;
        for (i = 3 + (int)(rndf() * 4.0f); i > 0; i--) {
            pev_add(t + (uint32_t)(at * AJ_SR), PH_CHIME, mtof((float)notes[(int)(rndf() * (float)n) % n]),
                    0.12f * (0.5f + 0.5f * rndf()), (rndf() - 0.5f) * 1.2f);
            at += 0.06f + rndf() * 0.39f;
        }
        break;
    }
    case AJ_TING:
        pev_add(t, PH_TING, 0.0f, 0.10f, -0.35f);
        break;
    case AJ_DRUM:
        pev_add(t, PH_DRUM, 0.0f, 0.32f * (0.9f + 0.2f * rndf()), -0.15f);
        break;
    case AJ_TAK:
        pev_add(t, PH_TAK, 0.0f, 0.26f * (0.9f + 0.2f * rndf()), 0.2f);
        break;
    case AJ_RAIN:
        rain.t0 = t;
        rain.len = (uint32_t)((2.0f + rndf() * 1.2f) * AJ_SR);
        break;
    default:
        break;
    }
}

/* once a block: the shaker's next sixteenths, the rainstick's seeds, the hits due */
static void perc_block(uint32_t n)
{
    const uint32_t six = (uint32_t)(60.0f / 84.0f / 4.0f * AJ_SR);
    int i, j;
    if (shk.on) {
        shk.sw += (1.0f - shk.sw) * fm_minf((float)n / (0.6f * AJ_SR), 1.0f);   /* it swells in */
        while ((int32_t)(shk.next - (s_clock + n)) < 0) {
            uint32_t q = shk.i & 3u, at = shk.next + (q & 1u ? six * 12u / 100u : 0u);   /* offbeats a touch late */
            float acc = q == 0 ? 1.0f : q == 2 ? 0.6f : 0.35f;
            at += (uint32_t)(int32_t)((rndf() - 0.5f) * 0.016f * AJ_SR);              /* +-8 ms, by hand */
            if (!(q == 3 && rndf() < 0.4f))  /* the last of four now and then left out */
                pev_add(at, PH_SHAKE, 0.0f, 0.55f * acc * shk.sw * (0.8f + 0.3f * rndf()), 0.25f + 0.1f * rnds());
            shk.next += six;
            shk.i++;
        }
    }
    if (rain.len) {                      /* the seeds fall thickest a little before the middle */
        float u = (float)(s_clock - rain.t0) / (float)rain.len, d, cnt;
        if (u >= 1.0f) {
            rain.len = 0;
        } else {
            d = u * (1.0f - u) * (1.0f - u) * 6.5f;   /* ~ a beta(2, 2.4), its peak 1 */
            for (cnt = d * 260.0f * 1.6f * (float)n / AJ_SR + rndf(); cnt >= 1.0f; cnt -= 1.0f)
                pev_add(s_clock + (uint32_t)(rndf() * (float)n), PH_GRAIN, 2500.0f + rndf() * 4500.0f,
                        0.5f * 0.35f * (0.2f + 0.8f * rndf()), (rndf() - 0.5f) * 0.6f + 0.1f);
        }
    }
    for (i = 0, j = 0; i < npe; i++) {   /* (a block's resolution: 5.8 ms; loose enough for hands) */
        if ((int32_t)(pev[i].at - (s_clock + n)) < 0)
            perc_hit(pev[i].kind, pev[i].f, pev[i].lvl, pev[i].pan);
        else
            pev[j++] = pev[i];
    }
    npe = j;
}

AJ_RAM void pv_run(pv_t *v, float *bl, float *br, uint32_t n)
{
    uint32_t i;
    int j, np = v->np;
    float lo, bp;
    for (i = 0; i < n; i++) {
        float x = 0.0f;
        if (v->glide > 0.0f)
            v->inc[0] += (v->inc_to - v->inc[0]) * v->glide;
        for (j = 0; j < np; j++) {
            v->ph[j] = wrap1(v->ph[j] + v->inc[j]);
            x += psin01(v->ph[j]) * v->amp[j];
            v->amp[j] *= v->k[j];
        }
        if (v->nz > 0.00001f) {
            svf(&v->bp, rnds(), v->g, v->kq, &lo, &bp);
            x += bp * v->kq * v->nz;
            v->nz *= v->nk;
        }
        bl[i] += x * v->gl;
        br[i] += x * v->gr;
    }
    if (v->life > n)
        v->life -= n;
    else
        v->on = 0;
}

/* ----------------------------------------------------------- the render --- */
static float motor_ph, trem_ph, wow_ph, g_tlp = 13000.0f, hiss_lp[2], cmp_env, cmp_g = 1.0f, lim_env, gain_now;
static float g_space, g_tape, g_mel;
static svf_t tlp[2];
#define LIM_T 0.89f                      /* the limiter: nothing past -1 dB */

void aj_init(void)
{
    int i;
    for (i = 0; i < NEP; i++)
        ep[i].st = ST_OFF;
    for (i = 0; i < NBR; i++)
        br[i].st = ST_OFF;
    for (i = 0; i < NPAD; i++)
        pad[i].st = bass[i].st = ST_OFF;
    rv_line[0] = rv_buf;
    for (i = 1; i < 4; i++)
        rv_line[i] = rv_line[i - 1] + RV_LEN[i - 1];
    g_space = aj_cfg.space;
    g_tape = aj_cfg.tape;
    g_mel = aj_cfg.mel;
    br_nz_k2 = ramp_k(0.9f, 0.35f, 0.44f);
    br_nz_n2 = (uint32_t)(0.44f * AJ_SR);
}

void aj_panic(void) { gain_now = 0.0f; }

void aj_shed(void)                       /* the four quietest voices letting go, then any pad letting go */
{
    int n, i;
    for (n = 0; n < 4; n++) {
        int pick = -1;
        for (i = 0; i < NEP; i++)
            if (ep[i].st == ST_REL && (pick < 0 || ep[i].env < ep[pick].env))
                pick = i;
        if (pick < 0)
            break;
        ep[pick].st = ST_OFF;
        aj_shed_n++;
    }
    for (i = 0; i < NBR; i++)
        if (br[i].st == ST_REL && br[i].env < 0.01f) {
            br[i].st = ST_OFF;
            aj_shed_n++;
        }
    for (i = 0; i < NPAD; i++)
        if (pad[i].st == ST_REL && pad[i].env < 0.3f) {
            pad[i].st = ST_OFF;
            aj_shed_n++;
        }
}

static void events(void)
{
    int i;
    while (q_r != q_w) {
        const ev_t *e = &q[q_r % NQ];
        if (e->type == EV_CHORD || e->type == EV_FADE) {
            int rs = e->type == EV_CHORD && e->restrike;
            float r = rs ? 0.35f : k_rel;
            for (i = 0; i < NEP; i++)
                if (!ep[i].mel)
                    ep_release(&ep[i], r);
            for (i = 0; i < NPAD; i++) {
                pb_release(&pad[i].st, &pad[i].env, &pad[i].k, &pad[i].cnt, rs ? 0.35f : k_rel + 1.0f, 0.006f);
                pb_release(&bass[i].st, &bass[i].env, &bass[i].k, &bass[i].cnt, r, 0.0005f);
            }
            if (e->type == EV_CHORD) {
                for (i = 0; i < e->n; i++)
                    ep_on(e->notes[i], e->vel * (0.85f + rndf() * 0.15f), aj_cfg.chord_voice == AJ_VIBES, 0, 0,
                          0.02f + (float)i * 0.022f, k_atk);
                pad_on(e->notes, e->n, 1.0f + k_atk);   /* (the sketch's 1.2 + 1.5 atk: too slow at full BLOOM) */
                if (e->bass >= 0)
                    bass_on(e->bass, 0.15f + k_atk * 0.5f);
            }
        } else if (e->type == EV_MEL_ON) {
            for (i = 0; i < NEP; i++)    /* the same key again: the last one lets go */
                if (ep[i].mel && ep[i].id == e->id && ep[i].st != ST_REL)
                    ep_release(&ep[i], k_rel);
            for (i = 0; i < NBR; i++)
                if (br[i].id == e->id && br[i].st != ST_OFF)
                    br_release(&br[i]);
            if (e->voice == AJ_BREATH)
                br_on(e->note - 12, e->vel, e->id);
            else
                ep_on(e->note, e->vel, e->voice == AJ_VIBES, 1, e->id, 0.01f, k_atk * 0.4f);   /* melody: quicker */
        } else if (e->type == EV_PERC) {
            perc_scale = e->pcs;
            perc_key(e->id, e->restrike);
        } else if (e->type == EV_HARP) {
            harp_sweep(e->pcs, e->bass, e->vel, e->delay);
        } else if (e->type == EV_MEL_OFF) {
            for (i = 0; i < NEP; i++)
                if (ep[i].mel && ep[i].id == e->id && ep[i].st != ST_OFF && ep[i].st != ST_REL)
                    ep[i].want_off = 1;
            for (i = 0; i < NBR; i++)
                if (br[i].id == e->id && br[i].st != ST_OFF && br[i].st != ST_REL)
                    br[i].want_off = 1;
        }
        q_r++;
    }
}

/* the block: each voice into its bus, then the effects, sample by sample (RAM code) */
#define AJ_MAXN 256u
static float b_ch[AJ_MAXN], b_vib[AJ_MAXN], b_mel[AJ_MAXN], b_vmel[AJ_MAXN], b_br[AJ_MAXN], b_dr[AJ_MAXN], b_hl[AJ_MAXN],
    b_hr[AJ_MAXN];
static svf_t hbody[2];
static float hlp[2], b_pl[AJ_MAXN], b_pr[AJ_MAXN], plp[4];
#define PRE_N 1323u                      /* the percussion's room, 30 ms late */
static float pre_buf[PRE_N];
static uint32_t pre_w;
static struct {                          /* what the effects need, worked out once a block */
    float al, ar, bl, br;                /* the tremolo's gains, and their steps */
    float glp, echog, dry, revg, a_tone, damp, g_drone, g_tape, g_mel, cmp_g, gain, pk, p_dry, p_wet;
    int limited;
} fx;

AJ_RAM void fx_run(int32_t *lr, uint32_t n)
{
    uint32_t i;
    float al = fx.al, ar = fx.ar, pk = 0.0f, lo, bp, gain_to = fx.gain;
    for (i = 0; i < n; i++) {
        float x, xm, xb, l, r, d, e, wl, wr, tl, tr, mot, pm, pd;
        /* the vibes through their motor: the fans' pulse, 5.5 Hz, 40 % deep (it sets them apart from the pad) */
        motor_ph = wrap1(motor_ph + 5.5f / AJ_SR);
        mot = 1.0f - 0.4f * (0.5f + 0.5f * psin01(motor_ph));
        /* the bus: the sketch's 0.6, the melody at MELODY's level, breath at 0.9 of that
         * (tuned on the FM-1, 2026-12-01: chords x 1.6, +4 dB over the sketch; melody x 1.85, -5 dB) */
        x = b_ch[i] + b_vib[i] * mot;
        xm = (b_mel[i] + b_vmel[i] * mot) * fx.g_mel * 1.85f;
        xb = b_br[i] * fx.g_mel * 1.85f * 0.9f;
        x = (x * 1.6f + xm + xb) * 0.6f;
        /* the tremolo, then the drone, before the tape */
        al += fx.bl;
        ar += fx.br;
        d = b_dr[i] * fx.g_drone;
        l = x * al + d;
        r = x * ar + d;
        {   /* the harp: its wooden body (a bell, +5 dB at 230 Hz, Q 1.1) and 4.2 kHz, into the bus */
            float hl = b_hl[i], hr = b_hr[i], hlo, hbp;
            svf(&hbody[0], hl, 0.01638f, 0.909f, &hlo, &hbp);
            hl += 0.778f * 0.909f * hbp;
            svf(&hbody[1], hr, 0.01638f, 0.909f, &hlo, &hbp);
            hr += 0.778f * 0.909f * hbp;
            hlp[0] += (hl - hlp[0]) * 0.45f;   /* ~4.2 kHz */
            hlp[1] += (hr - hlp[1]) * 0.45f;
            l += hlp[0] * 0.6f;
            r += hlp[1] * 0.6f;
        }
        /* the tape: wow (a delay, 15 ms, swinging by up to 3.5 ms at 0.55 Hz) and the highs going */
        tape_l[tw] = (int16_t)(a_clamp(l, -1.99f, 1.99f) * 16383.0f);
        tape_r[tw] = (int16_t)(a_clamp(r, -1.99f, 1.99f) * 16383.0f);
        wow_ph = wrap1(wow_ph + 0.55f / AJ_SR);
        {
            float dd = 0.015f * AJ_SR + fx.g_tape * 0.0035f * AJ_SR * sin01(wow_ph);
            l = tape_read(tape_l, dd);
            r = tape_read(tape_r, dd);
        }
        tw = (tw + 1u) & (DL - 1u);
        svf(&tlp[0], l, fx.glp, 1.4142f, &tl, &bp);
        svf(&tlp[1], r, fx.glp, 1.4142f, &tr, &bp);
        /* the percussion, set back: softened (6.5 kHz, twice), a little dry, the rest to the echo and, 30 ms late,
         * the room; SPACE moves it further off */
        plp[0] += (b_pl[i] - plp[0]) * 0.6f;
        plp[1] += (b_pr[i] - plp[1]) * 0.6f;
        plp[2] += (plp[0] - plp[2]) * 0.6f;
        plp[3] += (plp[1] - plp[3]) * 0.6f;
        pm = 0.5f * (plp[2] + plp[3]);
        pd = pre_buf[pre_w];
        pre_buf[pre_w] = pm;
        pre_w = pre_w + 1u >= PRE_N ? 0u : pre_w + 1u;
        /* the echo (0.52 s, 45 % back, darker each time; breath and the percussion send more) */
        e = echo_tick(0.5f * (tl + tr) * fx.echog + xb * 0.35f + pm * 0.5f, 0.52f, 0.45f, fx.a_tone);
        room(0.25f * (tl + tr) + 0.5f * e + pd * fx.p_wet, 0.93f, fx.damp, &wl, &wr);
        tl += plp[2] * fx.p_dry;
        tr += plp[3] * fx.p_dry;
        l = tl * fx.dry + wl * fx.revg + e;
        r = tr * fx.dry + wr * fx.revg + e;
        /* hiss */
        {
            float h0 = rnds(), h1 = rnds();
            hiss_lp[0] += (h0 - hiss_lp[0]) * 0.39f;          /* the noise less its lows: above ~3.5 kHz */
            hiss_lp[1] += (h1 - hiss_lp[1]) * 0.39f;
            l += (h0 - hiss_lp[0]) * fx.g_tape * 0.012f;
            r += (h1 - hiss_lp[1]) * fx.g_tape * 0.012f;
        }
        /* the compressor: 2 : 1 above -14 dB, 20 ms on, 0.5 s off (its gain worked out once a block) */
        lo = a_max(a_abs(l), a_abs(r));
        cmp_env += (lo - cmp_env) * (lo > cmp_env ? 0.0011f : 0.000045f);
        l *= fx.cmp_g;
        r *= fx.cmp_g;
        /* MASTER (the sketch's (master / 80)^2 x 1.8), then the limiter */
        gain_now += (gain_to - gain_now) * 0.004f;
        l *= gain_now;
        r *= gain_now;
        lo = a_max(a_abs(l), a_abs(r));
        lim_env = lo > lim_env ? lo : lim_env + (lo - lim_env) * 0.00009f;
        if (lim_env > LIM_T) {
            float g = LIM_T / lim_env;
            l *= g;
            r *= g;
            fx.limited = 1;
        }
        lo = a_max(a_abs(l), a_abs(r));
        pk = lo > pk ? lo : pk;
        lr[2 * i] = (int32_t)(a_clamp(l, -1.0f, 1.0f) * 8388000.0f);
        lr[2 * i + 1] = (int32_t)(a_clamp(r, -1.0f, 1.0f) * 8388000.0f);
    }
    fx.al = al;
    fx.ar = ar;
    fx.pk = pk;
}

void aj_render(int32_t *lr, uint32_t n, float gain)
{
    const aj_cfg_t c = aj_cfg;
    uint32_t i, k;
    float dt, inv, br_step[NBR], k_scoop, k_sus = tau_k(1.5f), k_hold, t_ang, g_lp;
    int nv = 0;

    if (n > AJ_MAXN) {                   /* (the platform's blocks are APP_BLOCK, 256) */
        aj_render(lr, AJ_MAXN, gain);
        aj_render(lr + 2u * AJ_MAXN, n - AJ_MAXN, gain);
        return;
    }
    dt = (float)n / AJ_SR;
    inv = 1.0f / (float)n;
    k_scoop = tau_k(0.07f) * (float)n;
    k_hold = tau_k(0.2f) * (float)n;
    k_atk = 0.006f + c.bloom * c.bloom * 3.2f;
    k_rel = 1.2f + c.space * 3.0f;
    events();
    if (drn_cur < 0 || drn[drn_cur].root != c.drone_root)
        drone_start(c.drone_root);
    /* the knobs, glided once a block (the sketch's setTargetAtTime .2 s) */
    g_space += (c.space - g_space) * k_hold;
    g_tape += (c.tape - g_tape) * k_hold;
    g_mel += (c.mel - g_mel) * fm_minf(tau_k(0.1f) * (float)n, 1.0f);
    g_pad = c.haze * 0.035f;
    g_drone += (c.drone * 0.09f - g_drone) * fm_minf(tau_k(0.6f) * (float)n, 1.0f);
    fx.dry = 1.0f - g_space * 0.45f;
    fx.revg = g_space * 0.9f;
    fx.echog = g_space * 0.3f;
    fx.damp = 1.0f - fm_exp2f(-6.2831853f * 1.442695f * 4200.0f / AJ_SR);
    fx.a_tone = fm_minf((1.0f - fm_exp2f(-6.2831853f * 1.442695f * 2200.0f / AJ_SR)) * 3.0f, 1.0f);
    g_tlp += ((13000.0f - g_tape * 9500.0f) - g_tlp) * 0.2f;
    fx.glp = tanw(g_tlp);
    fx.g_drone = g_drone;
    fx.g_tape = g_tape;
    fx.g_mel = g_mel;
    fx.gain = gain;
    fx.p_dry = 0.5f - 0.3f * g_space;
    fx.p_wet = 1.2f + 1.4f * g_space;
    fx.cmp_g = cmp_env > 0.2f ? fm_sqrtf(0.2f / cmp_env) : 1.0f;
    fx.limited = 0;

    /* melody notes asked off: let go once they have played their minimum */
    for (k = 0; k < NEP; k++)
        if (ep[k].want_off && ep[k].age >= ep[k].minlen) {
            ep[k].want_off = 0;
            ep_release(&ep[k], k_rel);
        }
    for (k = 0; k < NBR; k++) {
        if (br[k].want_off && br[k].age >= br[k].minlen) {
            br[k].want_off = 0;
            br_release(&br[k]);
        }
        if (br[k].st != ST_OFF) {        /* the pitch: glide each sample to where this block's should end */
            float to = br_block(&br[k], dt, fm_minf(k_scoop, 1.0f));
            br_step[k] = (to - br[k].inc) * inv;
        }
    }
    /* the tremolo: a stereo pan at 2.8 Hz, 0.35 deep, equal power, interpolated over the block */
    t_ang = (0.35f * sin01(trem_ph) + 1.0f) * 0.78539816f;
    fx.al = fm_cosf(t_ang);
    fx.ar = fm_sinf(t_ang);
    trem_ph = wrap1(trem_ph + 2.8f * dt);
    t_ang = (0.35f * sin01(trem_ph) + 1.0f) * 0.78539816f;
    fx.bl = (fm_cosf(t_ang) - fx.al) * inv;
    fx.br = (fm_sinf(t_ang) - fx.ar) * inv;
    /* the drone's filter */
    drn_lfo = wrap1(drn_lfo + 0.07f * dt);
    g_lp = tanw(520.0f + 260.0f * sin01(drn_lfo));

    for (i = 0; i < n; i++)
        b_ch[i] = b_vib[i] = b_mel[i] = b_vmel[i] = b_br[i] = b_dr[i] = b_hl[i] = b_hr[i] = b_pl[i] = b_pr[i] = 0.0f;
    perc_block(n);
    for (k = 0; k < NPV; k++)
        if (pv[k].on)
            PLAT_FAR(pv_run)(&pv[k], b_pl, b_pr, n);
    {   /* the harp's plucks that fall in this block */
        int j = 0, m;
        for (m = 0; m < npl; m++) {
            if ((int32_t)(pls[m].at - (s_clock + n)) < 0)
                string_start(pls[m].note, pls[m].lvl, pls[m].pan);
            else
                pls[j++] = pls[m];
        }
        npl = j;
    }
    for (k = 0; k < NSTR; k++)
        if (str[k].on)
            PLAT_FAR(str_run)(&str[k], b_hl, b_hr, n);
    for (k = 0; k < NEP; k++) {
        ep_t *v = &ep[k];
        if (v->st != ST_OFF)
            PLAT_FAR(ep_run)(v, v->vib ? (v->mel ? b_vmel : b_vib) : (v->mel ? b_mel : b_ch), n);
    }
    for (k = 0; k < NBR; k++)
        if (br[k].st != ST_OFF)
            PLAT_FAR(br_run)(&br[k], b_br, n, br_step[k], k_sus);
    for (k = 0; k < NPAD; k++) {
        if (pad[k].st != ST_OFF)
            PLAT_FAR(pad_run)(&pad[k], b_ch, n, g_pad);
        if (bass[k].st != ST_OFF)
            PLAT_FAR(bass_run)(&bass[k], b_ch, n);
    }
    for (k = 0; k < 2; k++)
        if (drn[k].on)
            PLAT_FAR(drone_run)(&drn[k], b_dr, n, g_lp);
    PLAT_FAR(fx_run)(lr, n);
    s_clock += n;

    for (k = 0; k < NEP; k++)
        nv += ep[k].st != ST_OFF;
    for (k = 0; k < NBR; k++)
        nv += br[k].st != ST_OFF;
    aj_voices = (uint8_t)nv;
    if (fx.pk > aj_peak)
        aj_peak = fx.pk;
    aj_limited += (uint32_t)fx.limited;
}
