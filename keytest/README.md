# KEYTEST

A test firmware for the FM-1, the first step of the ambient jazz build. It answers one question: how light a press
can the keys take before they misfire?

The FM-1's keys are pressure sensors read on a scale of 0 to 1023 (1023 is untouched). The stock firmware counts a
key only once its reading drops below 400, which takes a firm press. KEYTEST lets you raise that line and play.

| Control | |
| --- | --- |
| K1 | LIGHTNESS, 0 to 20. 0 is stock (below 400); each step adds 20, up to 800 |
| Keys | a fixed-velocity electric piano note, also sent over USB MIDI |
| PLAY | resets the counts |
| SAVE | keeps LIGHTNESS for the next power-on |

The screen counts PLAYED, MISSED (a key was touched but never counted) and DOUBLES (a key counted twice within
120 ms: a press that bounced). The bar shows how deep the last press went against the line; the bottom row shows
every key's live reading.

The 20 keys from F3 to C5 have the sensor. The top seven (C#5 to G5) are read as on or off only, so LIGHTNESS
does not change them.

## How to test

1. Install with M-Flasher, as with DREAM.
2. At LIGHTNESS 0, play softly the way you'd want to play the jazz build. Watch MISSED climb.
3. Turn K1 up a step or two, press PLAY to reset, play the same way again.
4. Stop at the first setting where soft presses count and DOUBLES stays at 0. Also rest a finger lightly on a key,
   and play fast runs, to check nothing fires on its own. Then try one or two steps higher to find where it breaks.
5. Note the number (and the DEEPEST readings of your softest presses). That becomes the jazz build's setting.

Build: `python3 base/tools/build.py keytest` (JieLi toolchain); host simulator: `--host`, then
`keytest/build/host/keytest_host keytest/tests/basic.txt keytest/build/host`.
