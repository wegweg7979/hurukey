/* hurukey_shared.h - the GUI/CLI <-> plugin live state for hurukey.
 *
 * Same pattern as the rest of the suite: one mmap'd file in
 * $XDG_RUNTIME_DIR/hurukey-<uid>.shared (or $HURUKEY_SHARED):
 *   - parameters (30 floats, seqlock seq) written by the GUI or a CLI;
 *   - a small MPSC event ring for MIDI note/control events: the GUI keyboard,
 *     the ALSA-sequencer MIDI listener and tests all push into it; the plugin
 *     pops every audio block;
 *   - what the plugin is doing (pseq): levels, limiter gain reduction, voice
 *     count, spectrum bins.
 */
#ifndef HURUKEY_SHARED_H
#define HURUKEY_SHARED_H

#include <stddef.h>
#include <stdint.h>

#include "glue_spectrum.h"

#define HUK_SHARED_MAGIC 0x484B5931u /* "HKY1" */
#define HUK_SCHEMA       3u /* v3: arpeggiator params + published arp meters */
#define HUK_SHARED_SIZE  (1u * 1024u * 1024u)
#define HUK_BINS         GLUE_BINS
#define HUK_FFT_N        GLUE_FFT_N

/* Parameter indices: one flat float array so the seqlock region is trivially
 * copyable and the GUI/CLI/DSP agree on order. */
enum {
    HUK_P_OSC1_WAVE = 0,   /* 0 sine, 1 square, 2 saw, 3 triangle */
    HUK_P_OSC1_LEVEL,      /* 0..1 */
    HUK_P_OSC2_WAVE,
    HUK_P_OSC2_LEVEL,
    HUK_P_OSC2_DETUNE,     /* semitones, -24..24 */
    HUK_P_FILT_TYPE,       /* 0 low-pass, 1 high-pass, 2 band-pass, 3 off */
    HUK_P_CUTOFF,          /* Hz, 20..20000 */
    HUK_P_RESONANCE,       /* Q, 0.5..12 */
    HUK_P_FILT_ENV_AMT,    /* octaves, -4..4 */
    HUK_P_AMP_ATT,         /* ms */
    HUK_P_AMP_DEC,
    HUK_P_AMP_SUS,         /* 0..1 */
    HUK_P_AMP_REL,
    HUK_P_FILT_ATT,
    HUK_P_FILT_DEC,
    HUK_P_FILT_SUS,
    HUK_P_FILT_REL,
    HUK_P_LFO_WAVE,        /* 0 sine, 1 triangle, 2 square */
    HUK_P_LFO_RATE,        /* Hz, 0.05..20 */
    HUK_P_LFO_PITCH,       /* cents, 0..1200 */
    HUK_P_LFO_CUTOFF,      /* octaves, 0..4 */
    HUK_P_MASTER,          /* 0..1 */
    HUK_P_CEILING,         /* limiter ceiling, dBFS, -12..0 */
    HUK_P_ARP_ON,          /* 0 off, 1 on */
    HUK_P_ARP_HOLD,        /* 0 off, 1 latched: keep the last pattern after release */
    HUK_P_ARP_MODE,        /* 0 up, 1 down, 2 up-down, 3 down-up, 4 random, 5 played */
    HUK_P_ARP_BPM,         /* 40..280 */
    HUK_P_ARP_DIV,         /* 0 1/4, 1 1/8, 2 1/8., 3 1/8T, 4 1/16, 5 1/16T, 6 1/32 */
    HUK_P_ARP_GATE,        /* % of the step a note sounds, 10..100 */
    HUK_P_ARP_OCTAVES,     /* 1..4 octave range of the pattern */
    HUK_PARAM_COUNT
};

/* Arpeggiator modes (HUK_P_ARP_MODE values). */
enum {
    HUK_ARP_UP = 0,
    HUK_ARP_DOWN,
    HUK_ARP_UPDOWN,
    HUK_ARP_DOWNUP,
    HUK_ARP_RANDOM,
    HUK_ARP_PLAYED,
    HUK_ARP_MODE_COUNT
};

/* Arpeggiator divisions (HUK_P_ARP_DIV values), in beats per step. */
enum {
    HUK_ARP_DIV_4 = 0,
    HUK_ARP_DIV_8,
    HUK_ARP_DIV_8D,
    HUK_ARP_DIV_8T,
    HUK_ARP_DIV_16,
    HUK_ARP_DIV_16T,
    HUK_ARP_DIV_32,
    HUK_ARP_DIV_COUNT
};

typedef struct {
    float v[HUK_PARAM_COUNT];
} HukParams;

/* ---- MIDI event ring ---- */
#define HUK_EVENT_RING 256

enum {
    HUK_EV_NOTE_ON = 1,    /* a = note, b = velocity 1..127 */
    HUK_EV_NOTE_OFF,       /* a = note */
    HUK_EV_PITCH_BEND,     /* a = 0..16383, 8192 = centre */
    HUK_EV_CONTROL,        /* a = CC, b = value */
    HUK_EV_ALL_OFF
};

typedef struct {
    uint32_t type;
    uint32_t a;
    uint32_t b;
    uint32_t ch;          /* MIDI channel 0..15 (0 for GUI/computer keys) */
} HukEvent;

typedef struct {
    unsigned int magic;
    int fs;
    uint32_t schema;

    /* ---- parameters, written under seq ---- */
    volatile unsigned int seq;
    HukParams params;

    /* ---- what the plugin is doing, written under pseq ---- */
    volatile unsigned int pseq;
    int running;
    int bypassed;
    unsigned long long frames;
    float in_level_db, out_level_db;
    float lim_gain_db;          /* worst limiter reduction in the last block, <= 0 */
    int voices;                 /* active voices */
    double lfo_value;           /* current LFO output, -1..1 */
    int arp_note;               /* arpeggiator pitch sounding right now, -1 when idle */
    int arp_held;               /* notes currently held by the arpeggiator */
    float in_bins_db[HUK_BINS];
    float out_bins_db[HUK_BINS];

    /* ---- MIDI event ring: writers lock ev_lock, advance ev_head after
     * writing the slot; the plugin is the only consumer and advances ev_tail.
     * head/tail are free-running counters modulo the ring size. ---- */
    volatile unsigned int ev_lock;
    volatile unsigned int ev_head;
    volatile unsigned int ev_tail;
    HukEvent ev[HUK_EVENT_RING];
} HurukeyShared;

#ifdef __cplusplus
extern "C" {
#endif

/* Default path: $HURUKEY_SHARED if set, else $XDG_RUNTIME_DIR/hurukey-<uid>.shared. */
int hurukey_shared_default_path(char *buf, size_t n);
HurukeyShared *hurukey_shared_open(const char *path, int create);
void hurukey_shared_close(HurukeyShared *sh);
int  hurukey_shared_initialised(const HurukeyShared *sh);
int  hurukey_shared_read_params(const HurukeyShared *sh, HukParams *out);
void hurukey_shared_write_params(HurukeyShared *sh, const HukParams *in);

/* Ring helpers: push is safe from several processes, pop only from the audio
 * thread. push returns 1 if queued, 0 if the ring was full/busy (dropped). */
int hurukey_shared_push_event(HurukeyShared *sh, const HukEvent *e);
int hurukey_shared_pop_event(HurukeyShared *sh, HukEvent *out);

/* Factory defaults / clamp (shared by DSP, CLI and GUI). */
void hurukey_params_default(HukParams *p);
void hurukey_params_clamp(HukParams *p);
const char *hurukey_param_key(int idx); /* stable KEY names for CLI/preset files */

/* Built-in arpeggiator presets: named combinations of the arp parameters
 * only (mode/division/tempo/gate/octaves/hold, arp switched on). Applying
 * one never touches the oscillator/filter/envelope patch. */
typedef struct {
    const char *name;
    int mode;       /* HUK_ARP_* */
    int div;        /* HUK_ARP_DIV_* */
    int octaves;    /* 1..4 */
    int hold;       /* 0/1 latched */
    float bpm;      /* 40..280 */
    float gate;     /* % of step, 10..100 */
} HukArpPreset;

int hurukey_arp_preset_count(void);
const HukArpPreset *hurukey_arp_preset_at(int idx);
const HukArpPreset *hurukey_arp_preset_find(const char *name); /* case-insensitive */
void hurukey_params_apply_arp_preset(HukParams *p, const HukArpPreset *preset);
/* Index of the built-in preset whose arp fields (incl. arp_on) exactly match
 * *p, or -1 when the arp settings are custom. */
int hurukey_params_match_arp_preset(const HukParams *p);

/* Preset file: KEY=VALUE lines (same names as `hurukey --defaults`).
 * Default path: $HURUKEY_PRESET else $XDG_CONFIG_HOME/hurukey/preset.txt
 * (or ~/.config/hurukey/preset.txt). Save is atomic (tmp + rename).
 * Load merges the keys present in the file over *out; returns the number
 * applied, or -1 when the file cannot be opened. */
int hurukey_preset_default_path(char *buf, size_t n);
int hurukey_params_save_file(const HukParams *p, const char *path);
int hurukey_params_load_file(const char *path, HukParams *out);

#ifdef __cplusplus
}
#endif
#endif
