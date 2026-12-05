# JAZZBIENT

An idiot-proof ambient jazz instrument for the M-Vave FM-1. Not jazz, ambient jazz: the harmony and colors of jazz,
with no swing, no walking bass and no fake horn solos. Pick a mood and a key, then play chords with your left hand
and melody with your right. Every key lands on something that belongs.

After Promises (Floating Points and Pharoah Sanders), Alice Coltrane's Journey in Satchidananda, Jon Hassell, Arve
Henriksen and Nala Sinephro.

**This is a beta (v0.9).** It plays and it's stable, but it's still being tuned by ear. Your feedback shapes the
next version: see [Feedback](#feedback).

![JAZZBIENT on the FM-1](app/docs/img/screen-playing.png)

## Install

1. Download `jazzbient-0.9-beta.fwsc` from the
   [v0.9-beta release](https://github.com/sethgraves/fm1-jazz/releases/tag/v0.9-beta).
2. Install it with M-Flasher, the same way as any other FM-1 firmware.

It replaces whatever firmware is on your FM-1. To go back, install the other firmware the same way.

## Playing

| Keys | |
| --- | --- |
| F3 to E4, white | the seven chords of the mood. C is home. A chord rings until you play the next one |
| F4 to G5 | melody notes on the same scale (a black key plays the white key below it) |
| F#3 | a harp sweep over the chord |
| C#4 | fade the chord out |

Chords are built from the mood's scale in stacked thirds, voiced without the root over a separate bass note, and
each one moves to the nearest inversion of the last, so changes always sound smooth.

## Controls

| Control | |
| --- | --- |
| PRESETS | mood: Silent Way (Dorian), Promises (Lydian), Satchidananda (Mixolydian), Night (Aeolian), Noir (Phrygian) |
| ALGORITHM | key |
| SELECT | color: 7ths, 9ths, or 11ths and 13ths |
| MASTER | volume |
| K1 | BLOOM: how slowly notes swell in |
| K2 | SPACE: the echo and the room |
| K3 | DRIFT: how much it plays on its own when you stop |
| K4 | HARP: how often a chord change brings a harp sweep |
| GLO held + K1 | TAPE: wow, darkening and hiss |
| GLO held + K2 | HAZE: the pad under the chords |
| GLO held + K3 | DRONE: the tanpura-like bed on the key's root |
| GLO held + K4 | MELODY: the melody's level |
| PLAY | fade the chord out |
| ARP | a harp sweep |
| SEQ | Drift on / off |
| ENV | chord voice: Rhodes or Vibes |
| LFO | melody voice: Rhodes, Vibes or Breath (a Hassell-style air voice) |
| OCT- / OCT+ | the melody's octave |
| SAVE | keep everything as the sound it starts with |
| HOME | a meter, for testing: the busiest moment since the last press, and any audio dropouts |

**Drift:** about 4 seconds after you stop playing, while a chord is ringing, JAZZBIENT carries on softly by
itself: little figures, Breath notes, now and then a harp sweep, and every so often a new chord from the mood. Play
anything and it steps back.

It starts in Silent Way, in D, with 9ths, Rhodes chords and a Breath melody.

## Good to know

- The keys respond to a light touch, except the top seven (C#5 to G5), which need a firmer press: the FM-1 has no
  pressure sensing on that row.
- Every key plays at the same level. The FM-1's keys don't sense velocity.
- Notes, chords and melody go out over USB MIDI (chords on channel 1, melody on channel 2).

## Feedback

- **Quick reactions, sounds, recordings:** the JAZZBIENT thread in the M-Vave FM-1 Facebook group.
- **Bugs and detailed notes:** [open an issue here](https://github.com/sethgraves/fm1-jazz/issues/new/choose)
  (a free GitHub account is needed). There's a form for each.

Most useful to hear about:
- Anything that sounds wrong, harsh, too loud or too quiet, and with which settings.
- Moods, keys or chords that don't sound like they belong.
- Whether Drift feels like it's playing along with you or getting in the way.
- Clicks, glitches or dropouts: press HOME and note what it shows.
- What you'd change, and what you'd leave alone.

## For developers

Built on [fm1-base](https://github.com/charlesvestal/fm1-base) by Charles Vestal and felucca-bsp, from Felucca by Leo
Kuroshita (Hugelton Instruments). Its sound and chord logic were sketched in a browser first; a test checks the
firmware's chords against the sketch's for every mood, key and color.

- `app/`: the firmware (`python3 base/tools/build.py app`, or `--host` for the simulator)
- `keytest/`: the test firmware used to tune the keys' sensitivity
- `base/`: fm1-base, vendored

MPL-2.0, as fm1-base.
