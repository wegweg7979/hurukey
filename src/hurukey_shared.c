/* hurukey_shared.c - hurukey's shared state file on top of glue_shared. */
#include "hurukey_shared.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "glue_shared.h"

#define HUK_SHARED_MAGIC_LEGACY 0x484B5930u /* "HKY0": reserved, never written */
#define HUK_SHARED_LEGACY_SIZE  ((size_t)1 << 50)

static void huk_shared_reset(GlueShared *g, void *user)
{
    (void)g;
    HurukeyShared *sh = (HurukeyShared *)user;
    memset(sh, 0, sizeof(*sh));
    sh->magic = HUK_SHARED_MAGIC;
    sh->schema = HUK_SCHEMA;
    sh->seq = 0;
    sh->pseq = 0;
    hurukey_params_default(&sh->params);
    sh->arp_note = -1;
    sh->arp_held = 0;
    sh->in_bins_db[0] = sh->out_bins_db[0] = 0.0f;
    for (int b = 0; b < HUK_BINS; ++b) {
        sh->in_bins_db[b] = -120.0f;
        sh->out_bins_db[b] = -120.0f;
    }
}

static GlueShared huk_desc(const HurukeyShared *sh)
{
    GlueShared g;
    glue_shared_desc(&g, (void *)sh, HUK_SHARED_SIZE, HUK_SHARED_MAGIC, HUK_SCHEMA,
                     offsetof(HurukeyShared, params), sizeof(HukParams),
                     offsetof(HurukeyShared, magic), offsetof(HurukeyShared, schema),
                     offsetof(HurukeyShared, seq), offsetof(HurukeyShared, pseq));
    return g;
}

HurukeyShared *hurukey_shared_open(const char *path, int create)
{
    if (!path || !*path) return NULL;
    GlueShared g;
    void *mem = glue_shared_open(&g, path, create, HUK_SHARED_MAGIC, HUK_SCHEMA,
                                 HUK_SHARED_SIZE,
                                 offsetof(HurukeyShared, params), sizeof(HukParams),
                                 offsetof(HurukeyShared, magic), offsetof(HurukeyShared, schema),
                                 offsetof(HurukeyShared, seq), offsetof(HurukeyShared, pseq),
                                 HUK_SHARED_MAGIC_LEGACY, HUK_SHARED_LEGACY_SIZE,
                                 huk_shared_reset, NULL, NULL, NULL);
    return mem ? (HurukeyShared *)mem : NULL;
}

void hurukey_shared_close(HurukeyShared *sh)
{
    if (!sh) return;
    GlueShared g = huk_desc(sh);
    glue_shared_close(&g);
}

int hurukey_shared_initialised(const HurukeyShared *sh)
{
    if (!sh) return 0;
    GlueShared g = huk_desc(sh);
    return glue_shared_initialised(&g);
}

int hurukey_shared_read_params(const HurukeyShared *sh, HukParams *out)
{
    if (!sh || !out) return 0;
    GlueShared g = huk_desc(sh);
    if (!glue_shared_read_params(&g, out)) return 0;
    hurukey_params_clamp(out);
    return 1;
}

void hurukey_shared_write_params(HurukeyShared *sh, const HukParams *in)
{
    if (!sh || !in) return;
    HukParams p = *in;
    hurukey_params_clamp(&p);
    GlueShared g = huk_desc(sh);
    glue_shared_write_params(&g, &p);
}

int hurukey_shared_push_event(HurukeyShared *sh, const HukEvent *e)
{
    if (!sh || !e) return 0;
    int locked = 0;
    for (int i = 0; i < 2000 && !locked; ++i) {
        unsigned int expect = 0;
        locked = __atomic_compare_exchange_n(&sh->ev_lock, &expect, 1u, 0,
                                             __ATOMIC_ACQUIRE, __ATOMIC_RELAXED) ? 1 : 0;
    }
    if (!locked) {
        /* The lock lives in a shared file that outlives its writers: a
         * process killed mid-push would wedge it at 1 forever and every
         * later event would be silently dropped. A live holder owns the
         * lock for nanoseconds-to-microseconds (one slot copy), so after a
         * long spin (orders of magnitude longer) still seeing it held,
         * assume the holder is dead and steal it. Worst case under a
         * pathological preemption is a lost/duplicated event, versus a
         * permanently dead MIDI path. */
        for (int i = 0; i < 100000; ++i) {
            if (__atomic_load_n(&sh->ev_lock, __ATOMIC_RELAXED) == 0) break;
        }
        if (__atomic_load_n(&sh->ev_lock, __ATOMIC_RELAXED) == 0) {
            for (int i = 0; i < 2000 && !locked; ++i) {
                unsigned int expect = 0;
                locked = __atomic_compare_exchange_n(&sh->ev_lock, &expect, 1u, 0,
                                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED) ? 1 : 0;
            }
        } else {
            unsigned int expect = 1;
            if (__atomic_compare_exchange_n(&sh->ev_lock, &expect, 0u, 0,
                                            __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                for (int i = 0; i < 2000 && !locked; ++i) {
                    unsigned int expect0 = 0;
                    locked = __atomic_compare_exchange_n(&sh->ev_lock, &expect0, 1u, 0,
                                                         __ATOMIC_ACQUIRE, __ATOMIC_RELAXED) ? 1 : 0;
                }
            }
        }
    }
    if (!locked) return 0;
    unsigned int head = __atomic_load_n(&sh->ev_head, __ATOMIC_RELAXED);
    unsigned int tail = __atomic_load_n(&sh->ev_tail, __ATOMIC_ACQUIRE);
    int ok = 0;
    if (head - tail < HUK_EVENT_RING) {
        sh->ev[head % HUK_EVENT_RING] = *e;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        __atomic_store_n(&sh->ev_head, head + 1u, __ATOMIC_RELEASE);
        ok = 1;
    }
    __atomic_store_n(&sh->ev_lock, 0u, __ATOMIC_RELEASE);
    return ok;
}

int hurukey_shared_pop_event(HurukeyShared *sh, HukEvent *out)
{
    if (!sh || !out) return 0;
    unsigned int tail = __atomic_load_n(&sh->ev_tail, __ATOMIC_RELAXED);
    unsigned int head = __atomic_load_n(&sh->ev_head, __ATOMIC_ACQUIRE);
    if (tail == head) return 0;
    *out = sh->ev[tail % HUK_EVENT_RING];
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&sh->ev_tail, tail + 1u, __ATOMIC_RELEASE);
    return 1;
}

int hurukey_shared_default_path(char *buf, size_t n)
{
    const char *explicit_path = getenv("HURUKEY_SHARED");
    if (explicit_path && *explicit_path)
        return snprintf(buf, n, "%s", explicit_path) < (int)n ? 0 : -1;
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (!runtime || !*runtime) return -1;
    return snprintf(buf, n, "%s/hurukey-%ld.shared", runtime, (long)getuid()) < (int)n ? 0 : -1;
}

void hurukey_params_default(HukParams *p)
{
    if (!p) return;
    memset(p, 0, sizeof(*p));
    p->v[HUK_P_OSC1_WAVE]    = 2.0f;   /* saw */
    p->v[HUK_P_OSC1_LEVEL]   = 0.75f;
    p->v[HUK_P_OSC2_WAVE]    = 1.0f;   /* square */
    p->v[HUK_P_OSC2_LEVEL]   = 0.35f;
    p->v[HUK_P_OSC2_DETUNE]  = 0.10f;  /* semitones */
    p->v[HUK_P_FILT_TYPE]    = 0.0f;   /* low-pass */
    p->v[HUK_P_CUTOFF]       = 3500.0f;
    p->v[HUK_P_RESONANCE]    = 1.2f;
    p->v[HUK_P_FILT_ENV_AMT] = 2.0f;
    p->v[HUK_P_AMP_ATT]      = 5.0f;
    p->v[HUK_P_AMP_DEC]      = 200.0f;
    p->v[HUK_P_AMP_SUS]      = 0.75f;
    p->v[HUK_P_AMP_REL]      = 250.0f;
    p->v[HUK_P_FILT_ATT]     = 5.0f;
    p->v[HUK_P_FILT_DEC]     = 250.0f;
    p->v[HUK_P_FILT_SUS]     = 0.40f;
    p->v[HUK_P_FILT_REL]     = 250.0f;
    p->v[HUK_P_LFO_WAVE]     = 0.0f;   /* sine */
    p->v[HUK_P_LFO_RATE]     = 5.0f;
    p->v[HUK_P_LFO_PITCH]    = 0.0f;
    p->v[HUK_P_LFO_CUTOFF]   = 0.0f;
    p->v[HUK_P_MASTER]       = 0.7f;
    p->v[HUK_P_CEILING]      = -1.0f;
    p->v[HUK_P_ARP_ON]       = 0.0f;    /* off */
    p->v[HUK_P_ARP_HOLD]     = 0.0f;    /* stop when the keys are released */
    p->v[HUK_P_ARP_MODE]     = 0.0f;    /* up */
    p->v[HUK_P_ARP_BPM]      = 120.0f;
    p->v[HUK_P_ARP_DIV]      = 1.0f;    /* 1/8 */
    p->v[HUK_P_ARP_GATE]     = 80.0f;
    p->v[HUK_P_ARP_OCTAVES]  = 1.0f;
}

/* Stable parameter names: the CLI (--defaults/--live/--set) and preset
 * files all speak these keys, in HUK_P_* order. */
static const char *const kParamKeys[HUK_PARAM_COUNT] = {
    "osc1_wave", "osc1_level", "osc2_wave", "osc2_level", "osc2_detune",
    "filt_type", "cutoff", "resonance", "filt_env_amt",
    "amp_att", "amp_dec", "amp_sus", "amp_rel",
    "filt_att", "filt_dec", "filt_sus", "filt_rel",
    "lfo_wave", "lfo_rate", "lfo_pitch", "lfo_cutoff",
    "master", "ceiling",
    "arp_on", "arp_hold", "arp_mode", "arp_bpm", "arp_div", "arp_gate",
    "arp_octaves"
};

const char *hurukey_param_key(int idx)
{
    if (idx < 0 || idx >= HUK_PARAM_COUNT) return "";
    return kParamKeys[idx];
}

void hurukey_params_clamp(HukParams *p)
{
    if (!p) return;
    float *v = p->v;
    /* NaN/Inf must not survive clamping: every comparison below is false for
     * NaN, so a single poisoned value would otherwise pass through and wedge
     * the DSP's smoothed state (cutoff_s, envelopes) forever. Restore the
     * factory default for any non-finite entry. */
    {
        HukParams def;
        hurukey_params_default(&def);
        for (int i = 0; i < HUK_PARAM_COUNT; ++i)
            if (!isfinite(v[i])) v[i] = def.v[i];
    }
    const float wave2 = 3.0f;
    if (v[HUK_P_OSC1_WAVE] < 0) v[HUK_P_OSC1_WAVE] = 0;
    if (v[HUK_P_OSC1_WAVE] > wave2) v[HUK_P_OSC1_WAVE] = wave2;
    if (v[HUK_P_OSC2_WAVE] < 0) v[HUK_P_OSC2_WAVE] = 0;
    if (v[HUK_P_OSC2_WAVE] > wave2) v[HUK_P_OSC2_WAVE] = wave2;
    if (v[HUK_P_OSC1_LEVEL] < 0) v[HUK_P_OSC1_LEVEL] = 0;
    if (v[HUK_P_OSC1_LEVEL] > 1) v[HUK_P_OSC1_LEVEL] = 1;
    if (v[HUK_P_OSC2_LEVEL] < 0) v[HUK_P_OSC2_LEVEL] = 0;
    if (v[HUK_P_OSC2_LEVEL] > 1) v[HUK_P_OSC2_LEVEL] = 1;
    if (v[HUK_P_OSC2_DETUNE] < -24) v[HUK_P_OSC2_DETUNE] = -24;
    if (v[HUK_P_OSC2_DETUNE] > 24) v[HUK_P_OSC2_DETUNE] = 24;
    if (v[HUK_P_FILT_TYPE] < 0) v[HUK_P_FILT_TYPE] = 0;
    if (v[HUK_P_FILT_TYPE] > 3) v[HUK_P_FILT_TYPE] = 3;
    if (v[HUK_P_CUTOFF] < 20) v[HUK_P_CUTOFF] = 20;
    if (v[HUK_P_CUTOFF] > 20000) v[HUK_P_CUTOFF] = 20000;
    if (v[HUK_P_RESONANCE] < 0.5f) v[HUK_P_RESONANCE] = 0.5f;
    if (v[HUK_P_RESONANCE] > 12) v[HUK_P_RESONANCE] = 12;
    if (v[HUK_P_FILT_ENV_AMT] < -4) v[HUK_P_FILT_ENV_AMT] = -4;
    if (v[HUK_P_FILT_ENV_AMT] > 4) v[HUK_P_FILT_ENV_AMT] = 4;
    const int ms_idx[] = { HUK_P_AMP_ATT, HUK_P_AMP_DEC, HUK_P_AMP_REL,
                           HUK_P_FILT_ATT, HUK_P_FILT_DEC, HUK_P_FILT_REL };
    for (size_t i = 0; i < sizeof(ms_idx) / sizeof(ms_idx[0]); ++i) {
        if (v[ms_idx[i]] < 0.5f) v[ms_idx[i]] = 0.5f;
        if (v[ms_idx[i]] > 8000.0f) v[ms_idx[i]] = 8000.0f;
    }
    if (v[HUK_P_AMP_SUS] < 0) v[HUK_P_AMP_SUS] = 0;
    if (v[HUK_P_AMP_SUS] > 1) v[HUK_P_AMP_SUS] = 1;
    if (v[HUK_P_FILT_SUS] < 0) v[HUK_P_FILT_SUS] = 0;
    if (v[HUK_P_FILT_SUS] > 1) v[HUK_P_FILT_SUS] = 1;
    if (v[HUK_P_LFO_WAVE] < 0) v[HUK_P_LFO_WAVE] = 0;
    if (v[HUK_P_LFO_WAVE] > 2) v[HUK_P_LFO_WAVE] = 2;
    if (v[HUK_P_LFO_RATE] < 0.05f) v[HUK_P_LFO_RATE] = 0.05f;
    if (v[HUK_P_LFO_RATE] > 20.0f) v[HUK_P_LFO_RATE] = 20.0f;
    if (v[HUK_P_LFO_PITCH] < 0) v[HUK_P_LFO_PITCH] = 0;
    if (v[HUK_P_LFO_PITCH] > 1200) v[HUK_P_LFO_PITCH] = 1200;
    if (v[HUK_P_LFO_CUTOFF] < 0) v[HUK_P_LFO_CUTOFF] = 0;
    if (v[HUK_P_LFO_CUTOFF] > 4) v[HUK_P_LFO_CUTOFF] = 4;
    if (v[HUK_P_MASTER] < 0) v[HUK_P_MASTER] = 0;
    if (v[HUK_P_MASTER] > 1) v[HUK_P_MASTER] = 1;
    if (v[HUK_P_CEILING] < -12) v[HUK_P_CEILING] = -12;
    if (v[HUK_P_CEILING] > 0) v[HUK_P_CEILING] = 0;
    if (v[HUK_P_ARP_ON] < 0) v[HUK_P_ARP_ON] = 0;
    if (v[HUK_P_ARP_ON] > 1) v[HUK_P_ARP_ON] = 1;
    if (v[HUK_P_ARP_HOLD] < 0) v[HUK_P_ARP_HOLD] = 0;
    if (v[HUK_P_ARP_HOLD] > 1) v[HUK_P_ARP_HOLD] = 1;
    if (v[HUK_P_ARP_MODE] < 0) v[HUK_P_ARP_MODE] = 0;
    if (v[HUK_P_ARP_MODE] > HUK_ARP_MODE_COUNT - 1) v[HUK_P_ARP_MODE] = HUK_ARP_MODE_COUNT - 1;
    if (v[HUK_P_ARP_BPM] < 40.0f) v[HUK_P_ARP_BPM] = 40.0f;
    if (v[HUK_P_ARP_BPM] > 280.0f) v[HUK_P_ARP_BPM] = 280.0f;
    if (v[HUK_P_ARP_DIV] < 0) v[HUK_P_ARP_DIV] = 0;
    if (v[HUK_P_ARP_DIV] > HUK_ARP_DIV_COUNT - 1) v[HUK_P_ARP_DIV] = HUK_ARP_DIV_COUNT - 1;
    if (v[HUK_P_ARP_GATE] < 10.0f) v[HUK_P_ARP_GATE] = 10.0f;
    if (v[HUK_P_ARP_GATE] > 100.0f) v[HUK_P_ARP_GATE] = 100.0f;
    if (v[HUK_P_ARP_OCTAVES] < 1) v[HUK_P_ARP_OCTAVES] = 1;
    if (v[HUK_P_ARP_OCTAVES] > 4) v[HUK_P_ARP_OCTAVES] = 4;
}

/* Built-in arpeggiator presets (arp parameters only). Order is the GUI
 * button order; indices here are what SynthModel/tests refer to. */
static const HukArpPreset kArpPresets[] = {
    /* name               mode             div             oct hold  bpm    gate */
    { "Classic Up",       HUK_ARP_UP,      HUK_ARP_DIV_8,  1, 0, 120.0f, 80.0f },
    { "Octave Excursion", HUK_ARP_UP,      HUK_ARP_DIV_16, 2, 0, 120.0f, 70.0f },
    { "Berlin School",    HUK_ARP_UPDOWN,  HUK_ARP_DIV_16, 2, 0, 128.0f, 60.0f },
    { "Downhill",         HUK_ARP_DOWN,    HUK_ARP_DIV_16, 2, 0, 126.0f, 65.0f },
    { "Random Walk",      HUK_ARP_RANDOM,  HUK_ARP_DIV_8,  2, 0, 112.0f, 75.0f },
    { "As Played",        HUK_ARP_PLAYED,  HUK_ARP_DIV_16, 1, 0, 100.0f, 90.0f },
    { "Wide Sweep",       HUK_ARP_UP,      HUK_ARP_DIV_8,  3, 0,  80.0f, 100.0f },
    { "Latched Pad",      HUK_ARP_UPDOWN,  HUK_ARP_DIV_4,  2, 1,  72.0f, 100.0f },
};

int hurukey_arp_preset_count(void)
{
    return (int)(sizeof(kArpPresets) / sizeof(kArpPresets[0]));
}

const HukArpPreset *hurukey_arp_preset_at(int idx)
{
    if (idx < 0 || idx >= hurukey_arp_preset_count()) return NULL;
    return &kArpPresets[idx];
}

static int ascii_lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

const HukArpPreset *hurukey_arp_preset_find(const char *name)
{
    if (!name || !*name) return NULL;
    for (int i = 0; i < hurukey_arp_preset_count(); ++i) {
        const char *a = kArpPresets[i].name, *b = name;
        while (*a && *b && ascii_lower((unsigned char)*a) == ascii_lower((unsigned char)*b)) {
            ++a; ++b;
        }
        if (*a == '\0' && *b == '\0') return &kArpPresets[i];
    }
    return NULL;
}

void hurukey_params_apply_arp_preset(HukParams *p, const HukArpPreset *preset)
{
    if (!p || !preset) return;
    p->v[HUK_P_ARP_ON] = 1.0f;
    p->v[HUK_P_ARP_HOLD] = (float)preset->hold;
    p->v[HUK_P_ARP_MODE] = (float)preset->mode;
    p->v[HUK_P_ARP_BPM] = preset->bpm;
    p->v[HUK_P_ARP_DIV] = (float)preset->div;
    p->v[HUK_P_ARP_GATE] = preset->gate;
    p->v[HUK_P_ARP_OCTAVES] = (float)preset->octaves;
    hurukey_params_clamp(p);
}

static int arp_field_eq(float a, float b)
{
    return fabsf(a - b) < 0.01f;
}

int hurukey_params_match_arp_preset(const HukParams *p)
{
    if (!p) return -1;
    if (!arp_field_eq(p->v[HUK_P_ARP_ON], 1.0f)) return -1;
    for (int i = 0; i < hurukey_arp_preset_count(); ++i) {
        const HukArpPreset *pr = &kArpPresets[i];
        if (arp_field_eq(p->v[HUK_P_ARP_HOLD], (float)pr->hold) &&
            arp_field_eq(p->v[HUK_P_ARP_MODE], (float)pr->mode) &&
            arp_field_eq(p->v[HUK_P_ARP_BPM], pr->bpm) &&
            arp_field_eq(p->v[HUK_P_ARP_DIV], (float)pr->div) &&
            arp_field_eq(p->v[HUK_P_ARP_GATE], pr->gate) &&
            arp_field_eq(p->v[HUK_P_ARP_OCTAVES], (float)pr->octaves))
            return i;
    }
    return -1;
}

int hurukey_preset_default_path(char *buf, size_t n)
{
    const char *explicit_path = getenv("HURUKEY_PRESET");
    if (explicit_path && *explicit_path)
        return snprintf(buf, n, "%s", explicit_path) < (int)n ? 0 : -1;
    const char *config = getenv("XDG_CONFIG_HOME");
    if (config && *config)
        return snprintf(buf, n, "%s/hurukey/preset.txt", config) < (int)n ? 0 : -1;
    const char *home = getenv("HOME");
    if (!home || !*home) return -1;
    return snprintf(buf, n, "%s/.config/hurukey/preset.txt", home) < (int)n ? 0 : -1;
}

/* mkdir -p for the preset file's parent directory (best effort). */
static void make_parent_dirs(const char *path)
{
    char buf[768];
    const size_t len = strlen(path);
    if (len == 0 || len >= sizeof(buf)) return;
    memcpy(buf, path, len + 1);
    for (char *slash = strchr(buf + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
        *slash = '\0';
        (void)mkdir(buf, 0755);
        *slash = '/';
    }
}

int hurukey_params_save_file(const HukParams *p, const char *path)
{
    if (!p || !path || !*path) return -1;
    make_parent_dirs(path);
    HukParams clamped = *p;
    hurukey_params_clamp(&clamped);
    char tmp[768];
    int tn = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
    if (tn < 0 || tn >= (int)sizeof(tmp)) return -1;
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    for (int k = 0; k < HUK_PARAM_COUNT; ++k)
        fprintf(f, "%s = %g\n", hurukey_param_key(k), (double)clamped.v[k]);
    if (fclose(f) != 0) { unlink(tmp); return -1; }
    if (rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}

int hurukey_params_load_file(const char *path, HukParams *out)
{
    if (!path || !out) return -1;
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int applied = 0;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        const char *key = line;
        while (*key && isspace((unsigned char)*key)) ++key;
        const char *kend = eq;
        while (kend > key && isspace((unsigned char)kend[-1])) --kend;
        const size_t kl = (size_t)(kend - key);
        if (kl == 0) continue;
        int found = -1;
        for (int k = 0; k < HUK_PARAM_COUNT; ++k) {
            const char *name = hurukey_param_key(k);
            if (strlen(name) == kl && !strncmp(name, key, kl)) found = k;
        }
        if (found < 0) continue;
        char *end = NULL;
        const double value = strtod(eq + 1, &end);
        if (end == eq + 1 || !isfinite(value)) continue;
        out->v[found] = (float)value;
        ++applied;
    }
    fclose(f);
    hurukey_params_clamp(out);
    return applied;
}
