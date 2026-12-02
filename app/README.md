# Ambient jazz (working title)

An idiot-proof ambient jazz instrument for the M-Vave FM-1. Not jazz, ambient jazz: the harmony and timbres of jazz,
with no swing, no walking bass and no fake horn solos. Every key lands on something that belongs.

The browser sketch is the reference for how it sounds and behaves; the chord logic is its code, and a test checks
the two give the same chords for every mood, key and color (`tests/chords_test.c` against `tests/chords_ref.js`).

## Playing

Pick a mood and a key once. White keys are the scale; C is always home; black keys never play a wrong note.

| Keys | |
| --- | --- |
| F3 to E4, white | the seven chords of the mood. A chord rings until the next |
| F4 to G5 | single melody notes on the same scale (a black key plays the white key below) |
| F#3 | a harp sweep over the chord |
| G#3 | freeze |
| A#3 | clear the frozen loops |
| C#4 | fade the chord |

## Controls

| Control | |
| --- | --- |
| PRESETS | mood: Silent Way (Dorian), Promises (Lydian), Satchidananda (Mixolydian), Night (Aeolian), Noir (Phrygian) |
| ALGORITHM | key |
| SELECT | color: 7ths, 9ths, 11ths and 13ths |
| MASTER | volume |
| K1 to K4 | BLOOM (how slowly notes swell in), SPACE (echo and room), DRIFT (v3), HARP (how often a chord change brings a sweep; 100: every other chord) |
| GLO held, K1 to K4 | TAPE (wow, darkening, hiss), HAZE (the pad), DRONE, MELODY level |
| PLAY | fade the chord |
| REC | freeze the last 5 seconds as a loop, stacking on what's frozen; hold to clear |
| ARP | a harp sweep |
| ENV | chord voice: Rhodes or Vibes |
| LFO | melody voice: Rhodes, Vibes or Breath |
| OCT- / OCT+ | the melody's octave |
| SAVE | keeps everything as the power-on sound |
| HOME | shows the CPU load (for testing) |

Power-on sound: Silent Way in D, 9ths, Rhodes chords, Breath melody.

## Roadmap

- v1: chords, moods, color, voice leading, Rhodes, Vibes, Breath, pad, bass, drone, space, tape
- v2 (this): harp, freeze
- v3: Drift
