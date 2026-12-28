/* SPDX-License-Identifier: MPL-2.0 */
/* A tiny Standard MIDI File reader: format 0/1, running status, tempo, note-on/off and controllers.
 * Storage-agnostic: the caller supplies a blocking random read. Ticks become milliseconds with the current tempo,
 * so a tempo change only affects events after it. All state is static: an at-most-8-track file, 256-byte windows,
 * and one pending event per track. */
#ifdef PLAT_HOST
#include <string.h>
#else
void *memset(void *d, int c, unsigned n);
int memcmp(const void *a, const void *b, unsigned n);
#endif
#include "midi_file.h"

#define MF_TRACKS 8u
#define MF_WIN 256u

typedef struct {
    uint32_t start, pos, end;          /* the track's chunk data: first byte, next window byte, end */
    uint32_t tick;                     /* this track's next event's tick */
    uint16_t at, n;                    /* the window's next byte and length */
    uint8_t run, done;                 /* running status; the track is exhausted */
    uint8_t kind, status, d1, d2, d3;  /* the pending event */
    uint8_t buf[MF_WIN];
} mf_trk_t;

static mf_trk_t mt[MF_TRACKS];
static uint8_t mt_n;
static uint32_t mt_ppq, mt_tempo = 500000u, mt_tick, mt_ms;
static mf_read_fn mt_read;
static int mt_on;

static uint32_t mf_be(const uint8_t *p, uint32_t n)
{
    uint32_t v = 0;
    while (n--)
        v = v << 8 | *p++;
    return v;
}

static int mf_get(mf_trk_t *t)
{
    uint32_t want;
    if (t->at < t->n)
        return t->buf[t->at++];
    if (t->pos >= t->end)
        return -1;
    want = t->end - t->pos;
    if (want > MF_WIN)
        want = MF_WIN;
    if (mt_read(t->pos, t->buf, want))
        return -1;
    t->pos += want;
    t->n = (uint16_t)want;
    t->at = 1;
    return t->buf[0];
}

static int mf_vlq(mf_trk_t *t, uint32_t *v)
{
    uint32_t x = 0;
    int i, c;
    for (i = 0; i < 4; i++) {
        if ((c = mf_get(t)) < 0)
            return -1;
        x = x << 7 | ((uint32_t)c & 0x7Fu);
        if (!(c & 0x80)) {
            *v = x;
            return 0;
        }
    }
    return -1;
}

static void mf_skip(mf_trk_t *t, uint32_t n)
{
    while (n--)
        if (mf_get(t) < 0)
            return;
}

/* parse the next event of track t into t->kind/status/d*, at t->tick. -1 ends the track. Meta, SysEx and realtime
 * entries are consumed here so the caller only ever sees MF_CHAN or MF_TEMPO events (except End of Track). */
static int mf_next_ev(mf_trk_t *t)
{
    for (;;) {
        uint32_t delta, len;
        int c;

        t->kind = 0;
        if (mf_vlq(t, &delta))
            return -1;
        t->tick += delta;
        if ((c = mf_get(t)) < 0)
            return -1;

        if (c & 0x80) {
            if (c < 0xF0)
                t->run = (uint8_t)c;
            if (c == 0xFF) {                                 /* meta */
                int type = mf_get(t);
                t->run = 0;                                  /* meta cancels running status */
                if (type < 0 || mf_vlq(t, &len))
                    return -1;
                if (type == 0x2F)                            /* End of Track */
                    return -1;
                if (type == 0x51 && len == 3) {
                    int a = mf_get(t), b = mf_get(t), d = mf_get(t);
                    if (d < 0)
                        return -1;
                    t->kind = 2;                              /* MF_TEMPO */
                    t->d1 = (uint8_t)a;
                    t->d2 = (uint8_t)b;
                    t->d3 = (uint8_t)d;
                    return 0;
                }
                mf_skip(t, len);
                continue;
            }
            if (c == 0xF0 || c == 0xF7) {                    /* SysEx: length, then bytes */
                t->run = 0;
                if (mf_vlq(t, &len))
                    return -1;
                mf_skip(t, len);
                continue;
            }
            if (c >= 0xF0)                                   /* a realtime byte has no place in a file */
                continue;
            t->status = (uint8_t)c;
            t->d1 = 0;
            t->d2 = 0;
        } else {
            if (!t->run)
                return -1;                                   /* a data byte with no running status */
            t->status = t->run;
            t->d1 = (uint8_t)c;
            t->d2 = 0;
        }
        t->kind = 1;                                         /* MF_CHAN */
        if ((t->status & 0xE0u) != 0xC0u) {                  /* not a program change */
            if ((c = mf_get(t)) < 0)
                return -1;
            t->d2 = (uint8_t)c;
        }
        return 0;
    }
}

int mf_open(uint32_t size, mf_read_fn read)
{
    uint8_t h[14];
    uint32_t base = 0, pos, hdr, fmt, ntrk, div;
    uint8_t i;

    if (!read)
        return -1;
    mf_close();
    mt_read = read;
    if (read(0, h, 12))
        return -1;
    if (!memcmp(h, "RIFF", 4) && !memcmp(h + 8, "RMID", 4)) {   /* RIFF RMID: its "data" chunk holds the file */
        for (pos = 12; pos + 8u <= size;) {
            uint32_t len;
            if (read(pos, h, 8))
                return -1;
            len = mf_be(h + 4, 4);
            if (!memcmp(h, "data", 4)) {
                base = pos + 8u;
                break;
            }
            if (len > size - pos - 8u)
                return -1;
            pos += 8u + len + (len & 1u);
        }
        if (!base)
            return -1;
    }
    if (read(base, h, 14) || memcmp(h, "MThd", 4))
        return -1;
    hdr = mf_be(h + 4, 4);
    fmt = mf_be(h + 8, 2);
    ntrk = mf_be(h + 10, 2);
    div = mf_be(h + 12, 2);
    if (fmt > 1u || !div || (div & 0x8000u) || hdr < 6u || hdr > size - base)
        return -1;
    mt_ppq = div;
    mt_tempo = 500000u;
    mt_tick = mt_ms = 0;
    mt_n = 0;
    for (pos = base + 8u + hdr; pos + 8u <= size && ntrk && mt_n < MF_TRACKS;) {
        uint8_t c[8];
        uint32_t len;
        if (read(pos, c, 8))
            break;
        len = mf_be(c + 4, 4);
        if (len > size - pos - 8u)
            len = size - pos - 8u;
        if (!memcmp(c, "MTrk", 4)) {
            mf_trk_t *t = &mt[mt_n++];
            memset(t, 0, sizeof *t);
            t->start = pos + 8u;
            t->pos = t->start;
            t->end = pos + 8u + len;
        }
        pos += 8u + len;
        ntrk--;
    }
    if (!mt_n)
        return -1;
    for (i = 0; i < mt_n; i++)
        mt[i].done = mf_next_ev(&mt[i]) != 0;
    mt_on = 1;
    return 0;
}

void mf_close(void)
{
    mt_on = 0;
    mt_read = 0;
    mt_n = 0;
}

int mf_active(void) { return mt_on; }
uint32_t mf_ppq(void) { return mt_ppq; }
uint32_t mf_tempo(void) { return mt_tempo; }

int mf_poll(uint32_t now_ms, void (*event)(uint8_t kind, uint8_t status, uint8_t d1, uint8_t d2, uint32_t value, uint32_t ms))
{
    uint32_t guard;

    if (!mt_on)
        return 0;
    for (guard = 0; guard < 512u; guard++) {
        uint32_t k, pick = MF_TRACKS, dt, us, add;
        mf_trk_t *t;

        for (k = 0; k < mt_n; k++) {
            if (!mt[k].done && (pick == MF_TRACKS || mt[k].tick < mt[pick].tick))
                pick = k;
        }
        if (pick == MF_TRACKS) {
            mf_close();
            return 0;
        }
        t = &mt[pick];
        dt = t->tick - mt_tick;
        us = mt_tempo / mt_ppq;                              /* whole microseconds per tick */
        if (us > 200000u)
            us = 200000u;
        add = dt / 1000u * us + (dt % 1000u) * us / 1000u;   /* no 64-bit multiply */
        mt_ms += add;
        mt_tick = t->tick;

        if (t->kind == 2) {                                  /* MF_TEMPO */
            uint32_t u = ((uint32_t)t->d1 << 16) | ((uint32_t)t->d2 << 8) | t->d3;
            mt_tempo = u >= 1000u && u <= 10000000u ? u : 500000u;
        }
        if (mt_ms > now_ms)                                  /* caller catches up on the next pass */
            return 1;
        if (event)
            event(t->kind, t->status, t->d1, t->d2,
                  t->kind == 2 ? ((uint32_t)t->d1 << 16) | ((uint32_t)t->d2 << 8) | t->d3 : t->d2, mt_ms);
        t->done = mf_next_ev(t) != 0;
    }
    return 1;
}
