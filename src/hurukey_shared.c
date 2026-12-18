/* hurukey_shared.c - hurukey's shared state file on top of glue_shared. */
#include "hurukey_shared.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
    for (int i = 0; i < 2000; ++i) {
        unsigned int expect = 0;
        if (__atomic_compare_exchange_n(&sh->ev_lock, &expect, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            locked = 1;
            break;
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
}

void hurukey_params_clamp(HukParams *p)
{
    if (!p) return;
    float *v = p->v;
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
}
