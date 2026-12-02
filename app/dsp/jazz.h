/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* The ambient jazz engine: the browser sketch's sound (Ambient Jazz Sketch, index.html), ported to the FM-1.
 *
 * Chords: an FM electric piano (or vibes) per voiced note, a soft detuned pad under them, a sine bass on the root.
 * Melody: the electric piano, vibes, or BREATH (after Jon Hassell and Arve Henriksen: a pitched tone with breath
 * noise, scooping up into each note, vibrato only on held notes, a quiet harmonizer shadow under it, extra echo).
 * Drone: a tanpura / organ bed on the key's root, fifth and octave, its filter drifting.
 * Then a stereo tremolo, the tape (wow, darkening, hiss), a feedback echo and a long room, a gentle compressor and a
 * limiter.
 *
 * Threads: aj_render() runs in the audio interrupt and reads aj_cfg once a block; the main loop writes aj_cfg and
 * sends chords and notes through a queue (aj_chord, aj_mel_on, ...). Float only, no libm (fastmath.h). */
#pragma once
#include <stdint.h>

#define AJ_SR 44100.0f
#define AJ_MAXCH 8                       /* notes in a voiced chord, at most */

enum { AJ_RHODES, AJ_VIBES, AJ_BREATH };

typedef struct {
    float bloom, space, tape, haze, drone, mel;   /* 0..1, the knobs as the sketch's 0..100 */
    uint8_t chord_voice;                 /* AJ_RHODES or AJ_VIBES */
    uint8_t drone_root;                  /* the key, 0..11 (C..B) */
} aj_cfg_t;

extern volatile aj_cfg_t aj_cfg;

void aj_init(void);
void aj_render(int32_t *lr, uint32_t n, float gain);   /* n stereo frames, 24-bit; gain: MASTER, 0..1 */
void aj_panic(void);
void aj_shed(void);                      /* too much at once: the quietest fading voices stop (the audio interrupt) */

/* from the main loop */
void aj_chord(const uint8_t *notes, int n, int bass, float vel, int restrike);   /* the last chord lets go */
void aj_fade(void);                      /* the chord lets go (PLAY) */
void aj_mel_on(int id, int note, int voice, float vel);   /* id: which key (its note-off) */
void aj_mel_off(int id);                 /* held at least through its attack: a quick tap still plays */
/* the harp, pedaled to the chord: a sweep over its tones (pcs: a bit per pitch class over root), up or down, loose;
 * scale: its level (1 a gesture, 0.5 Drift's); delay_s: when it starts */
void aj_harp(uint16_t pcs, int root, float scale, float delay_s);
/* freeze: the last 5 s of what's playing, looped with its seam crossfaded, stacked on what's frozen (two loops at
 * slightly different speeds, taken in turn; each freeze halves what was in its loop, so the oldest fades). Main loop
 * only (it bakes the loop there). aj_clear: they fade out over 2.5 s */
void aj_freeze(void);
void aj_clear(void);

/* for the screen and the tests */
extern volatile uint8_t aj_voices;       /* voices sounding */
extern volatile float aj_peak;           /* the output's peak since last read, 0..1 */
extern volatile uint32_t aj_limited;     /* blocks the limiter worked in */
extern volatile uint32_t aj_shed_n;      /* voices shed for time */
extern volatile uint8_t aj_layers;       /* freezes stacked since the last clear (the screen says up to 4) */
extern volatile uint32_t aj_plucks;      /* harp strings plucked */
