# JAZZBIENT: the firmware

How to install and play it is on the [front page](../README.md). This folder is the firmware's source:

- `app.c`: the instrument (keys, panel, screen, Drift)
- `chords.h`: the moods and the chord logic, ported line for line from the browser sketch
- `dsp/jazz.c`: the sound engine (Rhodes, Vibes, Breath, pad, bass, drone, harp, tape, echo, room); its per-sample
  loops run from RAM
- `tests/`: simulator scripts, and `chords_test.c` against `chords_ref.js` (the sketch's own chord code) for every
  mood, key and color

Build: `python3 base/tools/build.py app` (the JieLi toolchain; GitHub builds it on every push), or `--host` for the
simulator: `app/build/host/jazzbient_host app/tests/basic.txt app/build/host`.
