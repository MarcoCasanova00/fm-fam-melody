/* SPDX-License-Identifier: MPL-2.0 */
/* FM-FAM: the sound engine. One synth voice (two oscillators of 16 types with sync and FM, noise, a filter that is a
 * 4-pole ladder or a state-variable one, three envelopes, a patch bay), a drum synth voice, and the effects chain
 * (compressor, stutter, DJ filter, delay, reverb, limiter). Float DSP: the FM-1's chip has a single-precision FPU, no doubles. */
#include <stdint.h>
#include "plat.h"
#include "fastmath.h"
#include "dsp.h"

#define SR 44100.0f
#define PI_F 3.14159265f

uint8_t syn_eff[NSYN], kick_p[NKICK], fx_p[NFX], patch_src[NPATCH], patch_amt[NPATCH];
uint8_t fx_en = FX_DLY | FX_REV | FX_LIM;
static float pwm_w = 0.5f, pwm_ph;            /* the pulse width of the PWM wave, moved slowly */

static uint32_t rng = 0x2545F491u;
static float nz;                                /* this sample's noise, drawn once and shared by the voices */
static inline float noise(void) { return nz; }
static inline void noise_next(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    nz = (float)(int32_t)rng * (1.0f / 2147483648.0f);
}
static inline float sat(float x)               /* a soft clip with no divide: x - 4/27 x^3, flat at +-1.5 */
{
    x = fm_clampf(x, -1.5f, 1.5f);
    return x - x * x * x * (4.0f / 27.0f);
}
static inline float dec_coef(float d127, float t0, float octs)   /* a decay time of t0 * 2^(octs*d/127) s -> per sample */
{
    float tau = t0 * fm_exp2f(octs * d127 * (1.0f / 127.0f));
    return fm_expf(-1.0f / (tau * SR));
}
static inline float wrap1(float p) { return p - fm_floorf(p); }

/* ------------------------------------------------------------ oscillators --- */
static float blep(float t, float dt)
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
static inline float saw1(float p, float dt) { return 2.0f * p - 1.0f - blep(p, dt); }

/* the additive types: six harmonics of a sine, by the recurrence sin((n+1)x) = 2 cos x sin(nx) - sin((n-1)x) */
static const float HARM[3][6] = {{1.0f, 0.7f, 0.0f, 0.5f, 0.0f, 0.3f},        /* organ */
                                 {1.0f, 0.5f, 0.9f, 0.7f, 0.3f, 0.15f},       /* a vowel: "ah" */
                                 {1.0f, 0.9f, 0.8f, 0.6f, 0.4f, 0.25f}};      /* brass */
static const float HNORM[3] = {0.32f, 0.225f, 0.2f};
static float harm(uint32_t t, float ph)
{
    const float *a = HARM[t];
    float sn = fm_sin_turns(ph), c2 = 2.0f * fm_sin_turns(ph + 0.25f), sp = 0.0f, y = 0.0f, s2;
    for (int n = 0; n < 6; n++) {
        y += a[n] * sn;
        s2 = c2 * sn - sp;
        sp = sn;
        sn = s2;
    }
    return y * HNORM[t];
}

/* the 16 types: 0 TRI, 1 SAW, 2 SQR, 3 PLS, 4 SIN, 5 PWM, 6 SSW (three detuned saws), 7 FM (two operators), 8 ORG,
 * 9 VOW, 10 BRS (additive), 11 FLD (a folded sine), 12 DIG (a crushed triangle), 13 MTL (two squares, ring-modulated),
 * 14 NSE (noise held for a cycle), 15 BEL (inharmonic partials). ex: the type's own extra phases. */
static float osc(uint32_t w, float ph, float dt, float *ex)
{
    switch (w) {
    case 0:
        return 4.0f * fm_fabsf(ph - 0.5f) - 1.0f;
    case 1:
        return saw1(ph, dt);
    case 2:
        return (ph < 0.5f ? 1.0f : -1.0f) + blep(ph, dt) - blep(wrap1(ph + 0.5f), dt);
    case 3:
        return (ph < 0.18f ? 1.0f : -1.0f) + blep(ph, dt) - blep(wrap1(ph + 0.82f), dt);
    case 4:
        return fm_sin_turns(ph);
    case 5:
        return (ph < pwm_w ? 1.0f : -1.0f) + blep(ph, dt) - blep(wrap1(ph + 1.0f - pwm_w), dt);
    case 6:
        ex[0] = wrap1(ex[0] + dt * 0.9935f);
        ex[1] = wrap1(ex[1] + dt * 1.0079f);
        return (saw1(ph, dt) + saw1(ex[0], dt) + saw1(ex[1], dt)) * 0.42f;
    case 7:
        return fm_sin_turns(ph + 0.32f * fm_sin_turns(ph + ph));
    case 8:
    case 9:
    case 10:
        return harm(w - 8u, ph);
    case 11:
        return fm_sin_turns(0.38f * fm_sin_turns(ph));
    case 12:
        return fm_floorf((4.0f * fm_fabsf(ph - 0.5f) - 1.0f) * 3.0f + 0.5f) * (1.0f / 3.0f);
    case 13:
        ex[0] = wrap1(ex[0] + dt * 1.4471f);
        return (ph < 0.5f ? 0.7f : -0.7f) * (ex[0] < 0.5f ? 1.0f : -1.0f);
    case 14:
        if (ph < dt)
            ex[1] = noise();
        return ex[1];
    default:
        ex[0] = wrap1(ex[0] + dt * 2.756f);
        ex[1] = wrap1(ex[1] + dt * 5.404f);
        return (fm_sin_turns(ph) + 0.6f * fm_sin_turns(ex[0]) + 0.4f * fm_sin_turns(ex[1])) * 0.5f;
    }
}

/* the same shapes for the screen, over any number of cycles (no band-limiting, no state) */
float dsp_wave(uint32_t t, float ph)
{
    float p = wrap1(ph);
    switch (t) {
    case 0: return 4.0f * fm_fabsf(p - 0.5f) - 1.0f;
    case 1: return 2.0f * p - 1.0f;
    case 2: return p < 0.5f ? 1.0f : -1.0f;
    case 3: return p < 0.18f ? 1.0f : -1.0f;
    case 4: return fm_sin_turns(p);
    case 5: return p < 0.3f ? 1.0f : -1.0f;
    case 6: return (2.0f * p - 1.0f + 2.0f * wrap1(p + 0.19f) - 1.0f + 2.0f * wrap1(p * 1.01f + 0.62f) - 1.0f) * 0.4f;
    case 7: return fm_sin_turns(p + 0.32f * fm_sin_turns(p + p));
    case 8: case 9: case 10: return harm(t - 8u, p);
    case 11: return fm_sin_turns(0.38f * fm_sin_turns(p));
    case 12: return fm_floorf((4.0f * fm_fabsf(p - 0.5f) - 1.0f) * 3.0f + 0.5f) * (1.0f / 3.0f);
    case 13: return (p < 0.5f ? 0.7f : -0.7f) * (wrap1(ph * 1.4471f) < 0.5f ? 1.0f : -1.0f);
    case 14: return (float)(int32_t)(((uint32_t)(p * 6.0f) * 2654435761u) >> 24) * (1.0f / 128.0f) - 1.0f;
    default: return (fm_sin_turns(ph) + 0.6f * fm_sin_turns(ph * 2.756f) + 0.4f * fm_sin_turns(ph * 5.404f)) * 0.5f;
    }
}

/* ------------------------------------------------------------------ synth --- */
#define CTL 16u
typedef struct {
    float ph1, ph2, note, note_t, vel, acc;
    float veg, feg, aeg, atk_inc;
    int atk, rel, hold, use_patch;     /* hold: a lead note is open until its note-off */
    float gate;                        /* samples left of the gate (0: none), then the note is released */
    float vc, fc, ac;
    float lad[4], y4, s1, s2;
    float glc_rate, inv;
    int silent;
    float seqp, sh;                    /* the patch bay's sequencer pitch and sample-and-hold sources */
    float ex[2][2];                    /* each oscillator's extra phases (SSW, MTL, BEL), or a held noise value (NSE) */
    float inc1, inc2, fm, l1, l2, nse, drv, g, G, k, res, outg, vc16, fc16, accenv;
    uint32_t w1, w2, mode, n;
} synvoice_t;

static synvoice_t sy, ly;              /* sy: the FAM steps; ly: one held acid lead for MIDI melodies */

/* a 303-ish lead: a saw over a square sub-octave, low resonant ladder, filter sweep that stops above a floor,
 * a long gate only after note-off, and slide times long enough to hear across a 16th. Fixed, so the FAM sound stays. */
static const uint8_t LEAD_P[NSYN] = {
    64,  8, 110, 0,  40, 16, 24, 0,
     0,  0,  0, 95,  42,100,  0,115,
    50,  0, 105,100, 45,120,105, 64
};

static inline float patch(const synvoice_t *v, uint32_t dest, const float *src)   /* modulation, -1..1 */
{
    uint32_t s;
    if (!v->use_patch)                                  /* the lead has no cables: its character stays fixed */
        return 0.0f;
    s = patch_src[dest];
    if (!s || s >= NSRC)
        return 0.0f;
    return src[s] * ((float)patch_amt[dest] - 64.0f) * (1.0f / 63.0f);
}

static void voice_trig(synvoice_t *v, const uint8_t *p, float note, float vel,
                       int accent, float seq_pitch, float gate, int hold)
{
    v->note_t = note;
    if (p[P_GLD] < 3)
        v->note = note;
    v->vel = vel;
    v->acc = accent ? (float)p[P_ACC] * (1.0f / 127.0f) : 0.0f;
    v->accenv = v->acc;                        /* accents kick the lead's filter, then fade */
    v->veg = 1.0f;
    v->feg = 1.0f;
    v->aeg = p[P_ATK] < 2 ? 1.0f : 0.0f;
    v->atk = p[P_ATK] >= 2;
    v->rel = 0;
    v->hold = hold;
    v->gate = gate > 0.0f ? (gate < 32.0f ? 32.0f : gate) : 0.0f;
    v->atk_inc = 1.0f / (0.0005f * fm_exp2f(8.0f * (float)p[P_ATK] * (1.0f / 127.0f)) * SR);
    v->vc = dec_coef((float)p[P_VDEC], 0.004f, 9.0f);
    v->fc = dec_coef((float)p[P_FDEC], 0.004f, 9.0f);
    v->ac = dec_coef((float)p[P_ADEC], 0.004f, 9.5f);
    v->glc_rate = p[P_GLD] < 3 ? 1000.0f : 1.0f / (0.0005f * fm_exp2f(8.0f * (float)p[P_GLD] * (1.0f / 127.0f)) * SR);
    v->vc16 = v->vc * v->vc;
    v->vc16 *= v->vc16;
    v->vc16 *= v->vc16;
    v->fc16 = v->fc * v->fc;
    v->fc16 *= v->fc16;
    v->fc16 *= v->fc16;
    v->n = 0;
    v->silent = 0;
    v->seqp = seq_pitch;
    v->ex[0][0] = v->ex[1][0] = 0.33f;
    v->ex[0][1] = v->ex[1][1] = 0.66f;
    noise_next();
    v->sh = noise();
}

void dsp_syn_trig(float note, float vel, int accent, float seq_pitch, float gate)
{
    voice_trig(&sy, syn_eff, note, vel, accent, seq_pitch, gate, 0);
}

void dsp_lead_on(float note, float vel, int accent, float seq_pitch)
{
    if (ly.hold && !ly.silent && ly.aeg > 0.01f) {      /* 303 legato: move the pitch, keep the envelopes */
        ly.note_t = note;
        ly.vel = vel;
        ly.acc = accent ? (float)LEAD_P[P_ACC] * (1.0f / 127.0f) : 0.0f;
        if (accent)
            ly.accenv = ly.acc;
        ly.seqp = seq_pitch;
        ly.rel = 0;
        return;
    }
    voice_trig(&ly, LEAD_P, note, vel, accent, seq_pitch, 0.0f, 1);
}

void dsp_lead_off(void)
{
    if (!ly.hold)
        return;
    ly.hold = 0;
    ly.gate = 0.0f;
    ly.rel = 1;
    ly.atk = 0;
}


static void synth_ctl(synvoice_t *v, const uint8_t *p, const float *src)   /* control rate: pitch, filter, levels */
{
    float p1, p2, tune, cutoct, fc;
    v->veg *= v->vc16;
    v->feg *= v->fc16;
    if (v->hold && p[P_FEG] > 0 && v->feg < 0.38f)      /* a held lead keeps some squelch, not a closed thud */
        v->feg = 0.38f;
    v->note += (v->note_t - v->note) * (1.0f - fm_expf(-(float)CTL * v->glc_rate));
    tune = ((float)p[P_TUN] - 64.0f) * (1.0f / 64.0f);
    p1 = v->note + ((float)p[P_V1FRQ] - 64.0f) * 0.5f + v->veg * (float)p[P_V1EG] * (36.0f / 127.0f) + patch(v, D_VC1, src) * 24.0f + tune;
    p2 = v->note + ((float)p[P_V2FRQ] - 64.0f) * 0.5f + v->veg * (float)p[P_V2EG] * (36.0f / 127.0f) + patch(v, D_VC2, src) * 24.0f + tune;
    v->inc1 = fm_clampf(440.0f / SR * fm_exp2f((p1 - 69.0f) * (1.0f / 12.0f)), 0.0f, 0.45f);
    v->inc2 = fm_clampf(440.0f / SR * fm_exp2f((p2 - 69.0f) * (1.0f / 12.0f)), 0.0f, 0.45f);
    v->w1 = (uint32_t)(fm_clampf((float)p[P_V1WAV] + patch(v, D_WAV, src) * 64.0f, 0.0f, 127.0f)) >> 3;
    v->w2 = (uint32_t)p[P_V2WAV] >> 3;
    pwm_ph = wrap1(pwm_ph + (float)CTL * (1.3f / SR));
    pwm_w = 0.5f + 0.34f * (4.0f * fm_fabsf(pwm_ph - 0.5f) - 1.0f);
    v->fm = fm_clampf((float)p[P_FM] + patch(v, D_FM, src) * 64.0f, 0.0f, 127.0f) * (3.0f / 127.0f);
    v->l1 = (float)p[P_V1LVL] * (0.6f / 127.0f);
    v->l2 = (float)p[P_V2LVL] * (0.6f / 127.0f);
    v->nse = fm_clampf((float)p[P_NSE] + patch(v, D_NSE, src) * 64.0f, 0.0f, 127.0f) * (0.6f / 127.0f);
    v->drv = 1.0f + (float)p[P_DRV] * (3.0f / 127.0f);
    cutoct = (float)p[P_CUT] * (10.0f / 127.0f) + v->feg * (float)p[P_FEG] * (8.0f / 127.0f) + patch(v, D_CUT, src) * 5.0f;
    if (v->hold) {                                         /* the lead alone: an accent lifts the cutoff and fades */
        cutoct += v->accenv * 2.2f;
        v->accenv *= 0.999f;
    }
    fc = fm_clampf(20.0f * fm_exp2f(cutoct), 20.0f, 0.42f * SR);
    v->g = fm_tanf(PI_F * fc / SR);
    v->res = fm_clampf((float)p[P_RES] + patch(v, D_RES, src) * 64.0f, 0.0f, 127.0f) * (1.0f / 127.0f);
    v->mode = (uint32_t)p[P_MODE] >> 5;
    v->G = v->g / (1.0f + v->g);                          /* the ladder's one-pole gain */
    v->k = 2.0f - 1.96f * v->res;                         /* the state variable's damping */
    v->outg = (0.35f + 0.65f * v->vel) * (1.0f + v->acc * 1.2f) * (float)p[P_VOL] * (1.0f / 127.0f) * 1.6f;
    {                                                     /* 1 / (1 + k g + g g), once */
        float d = 1.0f + v->k * v->g + v->g * v->g;
        v->inv = 1.0f / d;
    }
}

static float synth_sample(synvoice_t *v, const uint8_t *p, const float *src)
{
    float x, o1, o2, out;
    if (v->silent)
        return 0.0f;
    if (v->n == 0u) {
        synth_ctl(v, p, src);
        v->n = CTL;
    }
    v->n--;
    if (v->hold) {                                         /* the lead holds a note until its note-off */
        if (v->atk) {
            v->aeg += v->atk_inc;
            if (v->aeg >= 1.0f) {
                v->aeg = 1.0f;
                v->atk = 0;
            }
        } else {
            v->aeg = 1.0f;
        }
    } else {
        if (v->gate > 0.0f) {                              /* the gate ends: the note is released in a few ms */
            v->gate -= 1.0f;
            if (v->gate <= 0.0f) {
                v->gate = 0.0f;
                v->rel = 1;
                v->atk = 0;
            }
        }
        if (v->atk) {
            v->aeg += v->atk_inc;
            if (v->aeg >= 1.0f) {
                v->aeg = 1.0f;
                v->atk = 0;
            }
        } else {
            v->aeg *= v->ac;
            if (v->rel)
                v->aeg *= 0.9965f;                         /* about 6 ms to a tenth */
            if (v->aeg < 0.00003f) {                       /* the note is over: nothing to compute until the next */
                v->silent = 1;
                v->aeg = 0.0f;
                v->lad[0] = v->lad[1] = v->lad[2] = v->lad[3] = v->y4 = v->s1 = v->s2 = 0.0f;
                return 0.0f;
            }
        }
    }
    o1 = osc(v->w1, v->ph1, v->inc1, v->ex[0]);
    v->ph1 += v->inc1;
    if (v->ph1 >= 1.0f) {
        v->ph1 -= 1.0f;
        if (p[P_SYN] >= 64)
            v->ph2 = 0.0f;
    }
    v->ph2 += v->inc2 * (1.0f + v->fm * o1);
    v->ph2 -= (float)(int32_t)v->ph2;
    if (v->ph2 < 0.0f)
        v->ph2 += 1.0f;
    o2 = osc(v->w2, v->ph2, v->inc2, v->ex[1]);
    x = sat((o1 * v->l1 + o2 * v->l2 + noise() * v->nse) * v->drv);
    if (v->mode == 0u) {                                   /* the 4-pole ladder, the feedback one sample late */
        float u = sat(x * (1.0f + v->res * 1.5f) - v->res * 3.8f * v->y4), vv;
        for (int i = 0; i < 4; i++) {
            vv = (u - v->lad[i]) * v->G;
            out = vv + v->lad[i];
            v->lad[i] = out + vv;
            u = out;
        }
        v->y4 = u;
        out = u;
    } else {                                               /* state variable: LP2, BP, HP */
        float hp, bp, lp;
        hp = (x - (v->k + v->g) * v->s1 - v->s2) * v->inv;
        bp = v->g * hp + v->s1;
        lp = v->g * bp + v->s2;
        v->s1 = v->g * hp + bp;
        v->s2 = v->g * bp + lp;
        out = v->mode == 1u ? lp : v->mode == 2u ? bp * (0.5f + 0.5f * v->k) : hp;
    }
    return out * v->aeg * v->outg;
}

/* ------------------------------------------------------------------- kick --- */
static struct {
    float ph, ph2, penv, aenv, click, vel, hpz, mph[6];
    float pc, ac, rate, gain;
    int live;
} kk;

/* a hit of the kick: VEL and ACCENT as ever; SEMIS moves its pitch (a step's own, in semitones) and GAIN (0..1) is that step's own volume */
void dsp_kick_hit(float vel, int accent, float semis, float gain)
{
    const uint8_t *p = kick_p;
    kk.ph = kk.ph2 = 0.0f;
    kk.penv = 1.0f;
    kk.aenv = 1.0f;
    kk.click = 1.0f;
    kk.vel = (0.5f + 0.5f * vel) * (accent ? 1.3f : 1.0f);
    kk.rate = semis == 0.0f ? 1.0f : fm_exp2f(semis * (1.0f / 12.0f));
    kk.gain = gain;
    kk.pc = dec_coef((float)p[K_PDC], 0.004f, 6.5f);
    kk.ac = dec_coef((float)p[K_ADC], 0.02f, 6.0f);
    kk.live = 1;
}
void dsp_kick_trig(float vel, int accent)
{
    dsp_kick_hit(vel, accent, 0.0f, 1.0f);
}

static const float METAL[6] = {1.0f, 1.4471f, 1.6170f, 1.9265f, 2.5028f, 2.6637f};

static float kick_sample(void)
{
    const uint8_t *p = kick_p;
    float f, o, base, drv;
    uint32_t w;
    if (!kk.live)
        return 0.0f;
    kk.penv *= kk.pc;
    kk.aenv *= kk.ac;
    kk.click *= 0.985f;
    if (kk.aenv < 0.0001f) {
        kk.live = 0;
        return 0.0f;
    }
    base = 25.0f * fm_exp2f((float)p[K_TUN] * (4.5f / 127.0f)) * kk.rate;
    f = base * (1.0f + (float)p[K_SWP] * (12.0f / 127.0f) * kk.penv);
    w = ((uint32_t)p[K_WAV] * 6u) >> 7;
    if (w == 5u) {                                      /* metal: six squares, high-passed noise, a hat */
        float s = 0.0f;
        for (int i = 0; i < 6; i++) {
            kk.mph[i] = wrap1(kk.mph[i] + base * 4.0f * METAL[i] / SR);
            s += kk.mph[i] < 0.5f ? 0.16f : -0.16f;
        }
        o = s + noise() * (float)p[K_NSE] * (1.0f / 127.0f) * 0.5f;
        {
            float a = 0.2f + (float)p[K_TON] * (0.7f / 127.0f), y = o - kk.hpz;
            kk.hpz += (o - kk.hpz) * (1.0f - a * 0.5f);    /* one pole: the low part out */
            o = y;
        }
    } else {
        kk.ph = wrap1(kk.ph + f / SR);
        switch (w) {
        case 0:
            o = fm_sinf(kk.ph * 2.0f * PI_F);
            break;
        case 1:
            o = 4.0f * fm_fabsf(kk.ph - 0.5f) - 1.0f;
            break;
        case 2:
            o = sat(fm_sinf(kk.ph * 2.0f * PI_F) * 3.0f);
            break;
        case 3: {                                       /* two operators */
            float ratio = 0.5f + (float)p[K_FMR] * (7.5f / 127.0f);
            kk.ph2 = wrap1(kk.ph2 + f * ratio / SR);
            o = fm_sinf(kk.ph * 2.0f * PI_F + fm_sinf(kk.ph2 * 2.0f * PI_F) * (float)p[K_FMA] * (6.0f / 127.0f) * kk.aenv);
            break;
        }
        default:                                        /* noise, low-passed by its pitch */
            kk.hpz += (noise() - kk.hpz) * fm_clampf(f * (6.0f / SR), 0.01f, 0.9f);
            o = kk.hpz * 2.0f;
            break;
        }
        o += noise() * (float)p[K_NSE] * (1.0f / 127.0f) * 0.4f * kk.aenv;
    }
    o = o * kk.aenv + noise() * kk.click * (float)p[K_CLK] * (1.0f / 127.0f) * 0.8f;
    drv = 1.0f + (float)p[K_DRV] * (5.0f / 127.0f);
    return sat(o * drv) * (float)p[K_LVL] * (1.0f / 127.0f) * kk.vel * kk.gain * 1.2f;
}

/* ------------------------------------------------------------ the effects --- */
/* the chain: compressor (in parallel), stutter, delay, reverb, DJ filter (a high-pass), limiter. */
#define DMAX 33000u
#define SMAX 16384u
static int16_t dly[2][DMAX] PLAT_POOL;
static int16_t stb[SMAX] PLAT_POOL;
#define RV_N 4
static const uint16_t RV_LEN[RV_N] = {1116, 1188, 1277, 1356};
static float rvc[RV_N][1400] PLAT_POOL;
static float rva[2][600] PLAT_POOL;
static float rvd[64] PLAT_POOL;                 /* the right channel: the same tail, 37 samples later, inverted */

static struct {
    uint32_t dw, sw, sstart, rvi[RV_N], rai[2], rdw;
    float step, dlen, comp_env, rvlp[RV_N], dfl[2];
    float sidx, sg, sspd;                       /* the stutter: where in its slice, its gain, its speed */
    int stut;
    uint32_t stut_len;
    float dj[2][2][2];                          /* the DJ filter: a channel, a stage, its two states */
} fx;

void dsp_tempo(float step_samples) { fx.step = step_samples; }

static const float SLICE_MUL[8] = {2.0f, 1.5f, 1.0f, 0.75f, 0.5f, 0.375f, 0.25f, 0.125f};   /* in 16ths */
void dsp_stutter(int on)
{
    if (on && !fx.stut) {
        float len = fx.step * SLICE_MUL[((uint32_t)fx_p[F_STS] * 8u) >> 7];
        fx.stut_len = (uint32_t)fm_clampf(len, 64.0f, (float)SMAX - 2.0f);
        fx.sstart = (fx.sw + SMAX - fx.stut_len) % SMAX;
        fx.sidx = 0.0f;
        fx.sg = 1.0f;
    }
    fx.stut = on;
}

static void zero(void *p, uint32_t n)
{
    uint32_t *w = (uint32_t *)p;
    for (n >>= 2; n; n--)
        *w++ = 0;
}

void dsp_init(void)
{
    zero(dly, sizeof dly);
    zero(stb, sizeof stb);
    zero(rvc, sizeof rvc);
    zero(rva, sizeof rva);
    zero(rvd, sizeof rvd);
    zero(&fx, sizeof fx);
    zero(&sy, sizeof sy);
    zero(&ly, sizeof ly);
    sy.use_patch = 1;                                  /* the FAM voice follows the patch bay */
    ly.use_patch = 0;                                  /* the lead does not: its sound stays fixed */
    zero(&kk, sizeof kk);
    fx.step = 5512.0f;
    fx.dlen = 11000.0f;
    fx.sg = 1.0f;
}

void dsp_panic(void)
{
    sy.aeg = 0.0f;
    ly.aeg = 0.0f;
    ly.hold = 0;
    ly.accenv = 0.0f;
    kk.live = 0;
}

static const uint8_t DLY_MUL[8] = {1, 2, 3, 4, 6, 8, 12, 16};

void dsp_render(int32_t *lr, uint32_t n, float gain)
{
    float src[NSRC];
    float cthr = 1.0f - (float)fx_p[F_CMA] * (0.011f / 1.0f) * 0.7f, cmix = (fx_en & FX_CMP) ? (float)fx_p[F_CMM] * (1.0f / 127.0f) : 0.0f;
    float cmk = 1.0f + (float)fx_p[F_CMG] * (1.2f / 127.0f), crel = 1.0f - (0.00005f + (float)fx_p[F_CMS] * (0.001f / 127.0f));
    float dmix = (fx_en & FX_DLY) ? (float)fx_p[F_DLM] * (1.0f / 127.0f) : 0.0f, dfb = (float)fx_p[F_DLF] * (0.85f / 127.0f);
    float dlp = 0.15f + (float)fx_p[F_DLK] * (0.8f / 127.0f);
    float smix = (float)fx_p[F_STM] * (1.0f / 127.0f), sdec = 1.0f - (float)fx_p[F_STD] * (0.5f / 127.0f);
    float rmix = (fx_en & FX_REV) ? (float)fx_p[F_RVM] * (1.0f / 127.0f) : 0.0f, rfb = 0.70f + (float)fx_p[F_RVS] * (0.27f / 127.0f);
    float rdamp = 0.9f - (float)fx_p[F_RVT] * (0.8f / 127.0f), rwid = (float)fx_p[F_RVW] * (1.0f / 127.0f);
    float jmix = (fx_en & FX_DJF) ? (float)fx_p[F_DJM] * (1.0f / 127.0f) : 0.0f;
    float lim = 0.3f + (float)fx_p[F_LIM] * (0.7f / 127.0f), ldrv = 1.3f * (1.0f + (float)fx_p[F_LMD] * (2.0f / 127.0f));
    float lsoft = (float)fx_p[F_LMS] * (1.0f / 127.0f), lout = (0.4f + 0.7f * (float)fx_p[F_LMO] * (1.0f / 127.0f)) * (1.0f / 0.95f);
    float dtarget = fx.step * (float)DLY_MUL[((uint32_t)fx_p[F_DLT] * 8u) >> 7];
    float jg = 0.0f, jk = 0.0f, jinv = 0.0f;
    int jst = fx_p[F_DJS] >= 64 ? 2 : 1;
    uint32_t i;
    while (dtarget > (float)(DMAX - 2u))
        dtarget *= 0.5f;
    {
        int want = (fx_en & FX_STU) != 0;
        if (want != (fx.stut != 0))
            dsp_stutter(want);
    }
    fx.sspd = fm_exp2f(((float)fx_p[F_STP] - 64.0f) * (1.0f / 64.0f));
    if (jmix > 0.0f) {                                   /* a state-variable high-pass, 12 or 24 dB */
        float fc = fm_clampf(20.0f * fm_exp2f((float)fx_p[F_DJC] * (8.6f / 127.0f)), 20.0f, 0.4f * SR);
        jg = fm_tanf(PI_F * fc / SR);
        jk = 2.0f - 1.9f * (float)fx_p[F_DJR] * (1.0f / 127.0f);
        jinv = 1.0f / (1.0f + jk * jg + jg * jg);
    } else {
        zero(fx.dj, sizeof fx.dj);
    }
    src[S_SEQP] = sy.seqp * (1.0f / 24.0f);
    src[S_SEQV] = sy.vel;
    src[S_NSE] = sy.sh;
    for (i = 0; i < n; i++) {
        float s, l, k, m, c, dl, dr, wl, wr, rin, a, e;
        uint32_t r;
        noise_next();
        src[S_VEG] = sy.veg;
        src[S_FEG] = sy.feg;
        src[S_AEG] = sy.aeg;
        src[S_KEG] = kk.live ? kk.aenv : 0.0f;
        s = synth_sample(&sy, syn_eff, src);
        l = synth_sample(&ly, LEAD_P, src);
        k = kick_sample();
        m = s + l + k;
        /* compressor, in parallel */
        if (cmix > 0.0f) {
            a = fm_fabsf(m);
            fx.comp_env = a > fx.comp_env ? a : fx.comp_env * crel;
            e = fx.comp_env;
            c = e > cthr ? (cthr + (e - cthr) * 0.25f) / e : 1.0f;
            m = m * (1.0f - cmix) + m * c * cmk * cmix;
        }
        /* stutter: the last slice, repeated while it is on, each time a little quieter and at its own speed */
        stb[fx.sw] = (int16_t)(fm_clampf(m, -1.0f, 1.0f) * 32000.0f);
        fx.sw = fx.sw + 1u >= SMAX ? 0u : fx.sw + 1u;
        if (fx.stut && smix > 0.0f) {
            uint32_t i0 = (uint32_t)fx.sidx, si = fx.sstart + i0, sj;
            float fr = fx.sidx - (float)i0, v;
            si = si >= SMAX ? si - SMAX : si;
            sj = si + 1u >= SMAX ? 0u : si + 1u;
            v = ((float)stb[si] * (1.0f - fr) + (float)stb[sj] * fr) * (1.0f / 32000.0f) * fx.sg;
            fx.sidx += fx.sspd;
            if (fx.sidx >= (float)fx.stut_len) {
                fx.sidx -= (float)fx.stut_len;
                fx.sg *= sdec;
            }
            m = m * (1.0f - smix) + v * smix;
        }
        /* delay: ping-pong, the feedback low-passed (nothing of it while its mix is 0) */
        wl = wr = m;
        if (dmix > 0.0f) {
            fx.dlen += (dtarget - fx.dlen) * 0.0005f;
            r = fx.dw + DMAX - (uint32_t)fx.dlen;
            r = r >= DMAX ? r - DMAX : r;
            dl = (float)dly[0][r] * (1.0f / 32000.0f);
            dr = (float)dly[1][r] * (1.0f / 32000.0f);
            fx.dfl[0] += (dr - fx.dfl[0]) * dlp;
            fx.dfl[1] += (dl - fx.dfl[1]) * dlp;
            dly[0][fx.dw] = (int16_t)(fm_clampf(m + fx.dfl[0] * dfb, -1.0f, 1.0f) * 32000.0f);
            dly[1][fx.dw] = (int16_t)(fm_clampf(fx.dfl[1] * dfb, -1.0f, 1.0f) * 32000.0f);
            fx.dw = fx.dw + 1u >= DMAX ? 0u : fx.dw + 1u;
            wl += dl * dmix;
            wr += dr * dmix;
        }
        /* reverb: four combs and two all-passes on the mono mix; the right side is the tail a moment later, inverted */
        if (rmix > 0.0f) {
            float acc = 0.0f, ra;
            rin = (wl + wr) * 0.5f * 0.12f;
            for (r = 0; r < RV_N; r++) {
                uint32_t ix = fx.rvi[r];
                float y = rvc[r][ix];
                fx.rvlp[r] += (y - fx.rvlp[r]) * (1.0f - rdamp);
                rvc[r][ix] = rin + fx.rvlp[r] * rfb;
                fx.rvi[r] = ix + 1u >= RV_LEN[r] ? 0u : ix + 1u;
                acc += y;
            }
            for (r = 0; r < 2u; r++) {
                uint32_t ix = fx.rai[r], len = r ? 441u : 556u;
                float y = rva[r][ix], v = acc - y * 0.5f;
                rva[r][ix] = v;
                acc = y + v * 0.5f;
                fx.rai[r] = ix + 1u >= len ? 0u : ix + 1u;
            }
            rvd[fx.rdw & 63u] = acc;
            ra = rvd[(fx.rdw - 37u) & 63u];
            fx.rdw++;
            wl += acc * rmix * 1.6f;
            wr += ((1.0f - rwid) * acc - rwid * ra) * rmix * 1.6f;
        }
        /* the DJ filter: everything below the cutoff goes (a high-pass), after the reverb so its tail goes too */
        if (jmix > 0.0f) {
            for (int ch = 0; ch < 2; ch++) {
                float x = ch ? wr : wl, in = x;
                for (int st = 0; st < jst; st++) {
                    float *z = fx.dj[ch][st], hp = (in - (jk + jg) * z[0] - z[1]) * jinv, bp = jg * hp + z[0], lp = jg * bp + z[1];
                    z[0] = jg * hp + bp;
                    z[1] = jg * bp + lp;
                    in = hp;
                }
                x = x * (1.0f - jmix) + in * jmix;
                if (ch)
                    wr = x;
                else
                    wl = x;
            }
        }
        /* the limiter, last: a pre-gain, a ceiling hard or soft, an output level */
        wl *= ldrv;
        wr *= ldrv;
        if (fx_en & FX_LIM) {
            float hl = fm_clampf(wl, -lim, lim), hr = fm_clampf(wr, -lim, lim);
            wl = (hl * (1.0f - lsoft) + lim * 0.95f * sat(wl / lim) * lsoft) * lout;
            wr = (hr * (1.0f - lsoft) + lim * 0.95f * sat(wr / lim) * lsoft) * lout;
        } else {                                         /* limiter off: a hard clip at the converter */
            wl *= 0.95f * lout;
            wr *= 0.95f * lout;
        }
        lr[2 * i] = (int32_t)(fm_clampf(wl, -1.0f, 1.0f) * gain);
        lr[2 * i + 1] = (int32_t)(fm_clampf(wr, -1.0f, 1.0f) * gain);
    }
}
