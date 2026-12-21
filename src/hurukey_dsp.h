/* hurukey_dsp.h - tiny polyphonic subtractive synth core.
 *
 * Per voice: two oscillators (sine / square / saw / triangle), amp ADSR,
 * 2-pole state-variable filter (LP/HP/BP) with its own ADSR, velocity.
 * Global: LFO (pitch + cutoff), pitch bend, sustain, master volume and a
 * look-ahead brickwall limiter. Pure C, no allocations in process().
 */
#ifndef HURUKEY_DSP_H
#define HURUKEY_DSP_H

#include "hurukey_shared.h"

#define HUK_MAX_VOICES 8
#define HUK_LOOKAHEAD_MS 5.0f
#define HUK_LIMIT_RELEASE_MS 60.0f

typedef struct {
    int active;
    int note;
    int chan;             /* MIDI channel that owns this voice, 0..15 */
    int sustained;
    int stage_amp;      /* 0 idle, 1 attack, 2 decay, 3 sustain, 4 release */
    int stage_filt;
    uint32_t vel;       /* 1..127 */
    unsigned long long age;
    double ph1, ph2;    /* 0..1 */
    float amp_env, filt_env;
    /* state-variable filter (TPT) state + coefficients, updated at control rate */
    float ic1, ic2;
    float g, k, a1, a2, a3;
    int ctl;
} HukVoice;

typedef struct {
    int fs, ch;
    int inited;
    int prm_valid;
    HukParams prm;

    /* smoothed globals */
    float master_s, cutoff_s;
    float cc7_s, cc7_tgt; /* CC7 channel volume 0..1 (multiplies master) */
    float bend_s[16];     /* smoothed pitch bend per MIDI channel (semitones) */
    float bend_tgt[16];   /* bend targets set by events */
    int sustain_ch[16];   /* CC64 pedal state per channel */
    double lfo_phase;
    float lfo_value;

    HukVoice voice[HUK_MAX_VOICES];
    unsigned long long note_counter;

    /* look-ahead limiter */
    int la_w;           /* look-ahead window, samples */
    int la_size;        /* delay ring size (la_w + 1) */
    float *dl_l, *dl_r;
    unsigned long long lim_t;
    float *dq_val;
    long *dq_idx;
    int dq_head, dq_len, dq_cap;
    float lim_gain;
    float lim_att, lim_rel;

    /* published per block */
    float lim_gr_db;    /* worst gain reduction in the last not-yet-read block */
    int active_voices;
} HukState;

void huk_dsp_init(HukState *s, int fs, int ch);
void huk_dsp_free(HukState *s);
void huk_dsp_set_params(HukState *s, const HukParams *p);
void huk_dsp_event(HukState *s, const HukEvent *e);
/* Interleaved stereo in place: passes the input through and adds the synth. */
void huk_dsp_process(HukState *s, float *buf, int frames);
int  huk_dsp_active_voices(const HukState *s);

#endif
