/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Seth Graves; built on fm1-base by Charles Vestal */
/* The moods and the chord logic: the sketch's semi(), chordFor(), chordName(), voiceChord(), melNote(), line for line.
 * Included by app.c after its settings (set.mood, set.key, set.color), and by tests/chords_test.c. */
/* ------------------------------------------------------------- moods --- */
typedef struct {
    const char *name, *mode;
    uint8_t s[7];                        /* the scale, semitones over the key */
    uint8_t off;                         /* where the key sits in its parent major scale (names: sharps or flats) */
} mood_t;
static const mood_t MOODS[] = {
    {"SILENT WAY", "Dorian", {0, 2, 3, 5, 7, 9, 10}, 2},
    {"PROMISES", "Lydian", {0, 2, 4, 6, 7, 9, 11}, 5},
    {"SATCHIDANANDA", "Mixolydian", {0, 2, 4, 5, 7, 9, 10}, 7},
    {"NIGHT", "Aeolian", {0, 2, 3, 5, 7, 8, 10}, 9},
    {"NOIR", "Phrygian", {0, 1, 3, 5, 7, 8, 10}, 4},
};
#define NMOOD 5
static const char *const COLOR_NAME[3] = {"7THS", "9THS", "13THS"};
static const char *const COLOR_LONG[3] = {"7ths", "9ths", "11ths & 13ths"};
static const char *const VOICE_NAME[3] = {"RHODES", "VIBES", "BREATH"};
static const char *const FLAT[12] = {"C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B"};
static const char *const SHARP[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const uint8_t WD[12] = {0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6};   /* a key's pitch class to its white degree */

/* ------------------------------------------------------------ the chords --- */
/* the sketch's semi(), chordFor(), chordName(), voiceChord(), melNote() */
static int fdiv7(int d) { return d >= 0 ? d / 7 : -((6 - d) / 7); }
static int semi(int d)
{
    int m = ((d % 7) + 7) % 7;
    return set.key + MOODS[set.mood].s[m] + 12 * fdiv7(d);
}
typedef struct {
    int root, n, t[8];                   /* the root's pitch class; the tones over it, semitones */
} chord_t;
static chord_t chord_for(int d)
{
    static const int NEXT[3] = {0, 1, 3};
    chord_t c;
    int r = semi(d), i, j, k;
    c.root = r % 12;
    c.n = 0;
    for (i = 0; i < 4; i++)
        c.t[c.n++] = semi(d + 2 * i) - r;
    for (k = 0; k < NEXT[set.color]; k++) {   /* 9th, 11th, 13th: not a half step over any tone so far */
        int e = semi(d + 8 + 2 * k) - r, clash = 0;
        for (j = 0; j < c.n; j++)
            if ((((e - c.t[j]) % 12) + 12) % 12 == 1)
                clash = 1;
        if (!clash)
            c.t[c.n++] = e;
    }
    return c;
}
static const char *note_name(int pc)
{
    int parent = (set.key - MOODS[set.mood].off + 12) % 12;   /* the parent major key: G D A E B take sharps */
    return (parent == 7 || parent == 2 || parent == 9 || parent == 4 || parent == 11 ? SHARP : FLAT)[pc % 12];
}
static void text_cat(char *d, const char *s)
{
    while (*d)
        d++;
    while (*s)
        *d++ = *s++;
    *d = 0;
}
static int streq(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}
static int has(const chord_t *c, int x)
{
    int i;
    for (i = 0; i < c->n; i++)
        if (c->t[i] == x)
            return 1;
    return 0;
}
static int has_pc(const chord_t *c, int p)
{
    int i;
    for (i = 0; i < c->n; i++)
        if (c->t[i] % 12 == p)
            return 1;
    return 0;
}
static void chord_name(const chord_t *c, char *out)
{
    char q[8];
    const char *add[4];
    int na = 0, i, m3 = has_pc(c, 3), b5 = has_pc(c, 6) && !has_pc(c, 7), M7 = has_pc(c, 11);
    q[0] = 0;
    text_cat(q, m3 ? (b5 ? "m7b5" : "m7") : (M7 ? "maj7" : "7"));
    if (has(c, 14) && !b5)               /* the 9th: the 7 becomes a 9 */
        for (i = 0; q[i]; i++)
            if (q[i] == '7') {
                q[i] = '9';
                break;
            }
    for (i = 0; i < c->n; i++) {
        int t = c->t[i];
        if (t == 17)
            add[na++] = "11";
        else if (t == 18)
            add[na++] = "#11";
        else if (t == 20)
            add[na++] = "b13";
        else if (t == 21)
            add[na++] = "13";
    }
    if (streq(q, "m9") && na && streq(add[0], "11")) {
        q[0] = 0;
        text_cat(q, "m11");
        for (i = 1; i < na; i++)
            add[i - 1] = add[i];
        na--;
    }
    out[0] = 0;
    text_cat(out, note_name(c->root));
    text_cat(out, q);
    if (na) {
        text_cat(out, "(");
        for (i = 0; i < na; i++) {
            if (i)
                text_cat(out, ",");
            text_cat(out, add[i]);
        }
        text_cat(out, ")");
    }
}

static int prev_v[8], prev_n;            /* the last voicing (the next is nearest to it); 0: none since a change */
static int voice_chord(const chord_t *c, int *v_out)
{
    int pcs[8], n = 0, i, r, b, best[8], bn = 0, cand[8];
    float bs = 1e9f;
    for (i = 0; i < c->n; i++) {         /* the pitch classes, rootless past 7ths, each once, ascending */
        int p = (c->root + c->t[i]) % 12, j, dup = 0;
        if (set.color > 0 && p == c->root)
            continue;
        for (j = 0; j < n; j++)
            dup |= pcs[j] == p;
        if (!dup)
            pcs[n++] = p;
    }
    for (i = 1; i < n; i++)
        for (r = i; r > 0 && pcs[r - 1] > pcs[r]; r--) {
            int t = pcs[r];
            pcs[r] = pcs[r - 1];
            pcs[r - 1] = t;
        }
    for (r = 0; r < n; r++)              /* each inversion, its lowest note anywhere from D3 to E4 */
        for (b = 50; b <= 64; b++) {
            int o0 = pcs[r], pass;
            if (b % 12 != o0)
                continue;
            for (pass = 0; pass < 2; pass++) {   /* as stacked; then with its second-highest note an octave down */
                float s, avg = 0.0f;
                int j;
                cand[0] = b;
                for (i = 1; i < n; i++) {
                    int x = cand[i - 1] + 1, want = pcs[(r + i) % n];
                    while (x % 12 != want)
                        x++;
                    cand[i] = x;
                }
                if (pass == 1) {
                    if (n < 4)
                        break;
                    cand[n - 2] -= 12;
                    for (i = 1; i < n; i++)
                        for (j = i; j > 0 && cand[j - 1] > cand[j]; j--) {
                            int t = cand[j];
                            cand[j] = cand[j - 1];
                            cand[j - 1] = t;
                        }
                    if (cand[0] < 45)
                        break;
                }
                if (!bn) {               /* (the sketch starts from its first candidate) */
                    for (i = 0; i < n; i++)
                        best[i] = cand[i];
                    bn = n;
                }
                if (cand[n - 1] > 80)
                    continue;
                for (i = 0; i < n; i++)
                    avg += (float)cand[i];
                avg /= (float)n;
                s = fm_fabsf(avg - 62.0f) * 0.2f;
                if (prev_n) {
                    for (i = 0; i < n; i++) {
                        int k2, mn = 999;
                        for (k2 = 0; k2 < prev_n; k2++) {
                            int dd = prev_v[k2] - cand[i];
                            dd = dd < 0 ? -dd : dd;
                            mn = dd < mn ? dd : mn;
                        }
                        s += (float)mn;
                    }
                } else {
                    s += fm_fabsf(avg - 62.0f);
                }
                if (s < bs) {
                    bs = s;
                    for (i = 0; i < n; i++)
                        best[i] = cand[i];
                    bn = n;
                }
            }
        }
    for (i = 0; i < bn; i++)
        v_out[i] = prev_v[i] = best[i];
    prev_n = bn;
    return bn;
}
static int mel_note(int d) { return 72 + semi(d) - (set.key > 6 ? 12 : 0); }

