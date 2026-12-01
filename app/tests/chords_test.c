/* SPDX-License-Identifier: MPL-2.0
 * The chord logic (chords.h) across every mood, key and color, a fixed run of chords from a fresh start each time:
 * the names, the voicings and the melody's notes, one line each, to compare with the sketch's (chords_ref.js).
 *   cc -I ../../base/include -I .. chords_test.c -o /tmp/ct && /tmp/ct > c.txt && node chords_ref.js > j.txt && diff c.txt j.txt */
#include <stdio.h>
#include <stdint.h>
#include "fastmath.h"
static struct { uint8_t mood, key, color; } set;
#include "chords.h"

int main(void)
{
    static const int RUN[] = {0, 3, 4, 1, 6, 5, 2, 0, 0, 4, 2, 6};
    int m, k, c, i, j;
    for (m = 0; m < NMOOD; m++)
        for (k = 0; k < 12; k++)
            for (c = 0; c < 3; c++) {
                set.mood = (uint8_t)m;
                set.key = (uint8_t)k;
                set.color = (uint8_t)c;
                prev_n = 0;
                for (i = 0; i < (int)(sizeof RUN / sizeof RUN[0]); i++) {
                    chord_t ch = chord_for(RUN[i]);
                    char name[32];
                    int v[8], n = voice_chord(&ch, v);
                    chord_name(&ch, name);
                    printf("%d %d %d %d %s", m, k, c, RUN[i], name);
                    for (j = 0; j < n; j++)
                        printf(" %d", v[j]);
                    printf("\n");
                }
                printf("mel");
                for (i = 0; i <= 14; i++)
                    printf(" %d", mel_note(i));
                printf("\n");
            }
    return 0;
}
