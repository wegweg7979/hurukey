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
/* Held-note slots the arpeggiator tracks (a generous handful of fingers on
 * keys at once, far beyond the 8 sounding voices) and the expanded
 * pattern length (held x max octaves). */
#define HUK_ARP_MAX_HELD 64
#define HUK_ARP_MAX_SEQ  (HUK_ARP_MAX_HELD * 4)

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

    /* Arpeggiator (monophonic steps over the held notes).
     * arp_held_* is the insertion-ordered set of physically held notes;
     * arp_seq_* is the expanded pattern (mode order x octaves) rebuilt
     * whenever the set, mode or octave count changes. Steps are triggered
     * from huk_dsp_process at sample accuracy when arp_on is set; incoming
     * note events then only maintain the held set instead of starting
     * voices directly. */
    int arp_held_note[HUK_ARP_MAX_HELD];
    int arp_held_chan[HUK_ARP_MAX_HELD];
    uint32_t arp_held_vel[HUK_ARP_MAX_HELD];
    int arp_held_len;
    int arp_seq_note[HUK_ARP_MAX_SEQ];
    int arp_seq_base[HUK_ARP_MAX_SEQ]; /* held pitch each step came from */
    int arp_seq_chan[HUK_ARP_MAX_SEQ];
    uint32_t arp_seq_vel[HUK_ARP_MAX_SEQ];
    int arp_seq_len;
    int arp_seq_dirty;
    int arp_running;            /* stepping (held notes present, or latched) */
    int arp_latched;            /* hold on: frozen pattern sounding with no keys down */
    int arp_snapshot;           /* hold on: sequence frozen at the first release */
    unsigned long long arp_step; /* steps triggered since the pattern (re)started */
    int arp_last_pos;           /* sequence index of the last step (-1 none) */
    int arp_trig_note;          /* last triggered pitch (for release), -1 none */
    int arp_trig_base;          /* held pitch it came from (pre-octave-shift) */
    int arp_trig_chan;
    int arp_sounding;           /* gate still open for arp_trig_note */
    int arp_gate_pending;       /* this step closes early (gate < 100%) */
    int arp_note;               /* pitch sounding now for meters/GUI, -1 idle */
    double arp_left;            /* samples until the next step */
    double arp_gate_left;       /* samples until the gate closes this step */
    uint32_t arp_rng;           /* xorshift state for random mode */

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
