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
| C#4 | fade the chord |

## Controls

| Control | |
| --- | --- |
| PRESETS | mood: Silent Way (Dorian), Promises (Lydian), Satchidananda (Mixolydian), Night (Aeolian), Noir (Phrygian) |
| ALGORITHM | key |
| SELECT | color: 7ths, 9ths, 11ths and 13ths |
| MASTER | volume |
| K1 to K4 | BLOOM (how slowly notes swell in), SPACE (echo and room), DRIFT (how much the machine plays on its own when you stop), HARP (how often a chord change brings a sweep; 100: every other chord) |
| GLO held, K1 to K4 | TAPE (wow, darkening, hiss), HAZE (the pad), DRONE, MELODY level |
| PLAY | fade the chord |
| ARP | a harp sweep |
| SEQ | Drift on / off |
| ENV | chord voice: Rhodes or Vibes |
| LFO | melody voice: Rhodes, Vibes or Breath |
| OCT- / OCT+ | the melody's octave |
| SAVE | keeps everything as the power-on sound |
| HOME | the meter (for testing): the busiest moment since the last press, what took the time, and any dropouts |

Power-on sound: Silent Way in D, 9ths, Rhodes chords, Breath melody.

## Roadmap

- v1: chords, moods, color, voice leading, Rhodes, Vibes, Breath, pad, bass, drone, space, tape
- v2: harp (freeze and hand percussion were tried and came out)
- v3 (this): Drift: 4 s after your hands come off, it plays on its own, well behind, until you play again
