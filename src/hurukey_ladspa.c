/* hurukey_ladspa.c - LADSPA wrapper around the hurukey synth core.
 *
 * One class: hurukey_synth (unique id 23001), 2 in / 2 out / 1 control (Bypass).
 * The audio input is passed through and the synth is added on top, so the
 * plugin works as a rack slot over system audio and as a standalone chain.
 * Parameters and MIDI events live in the shared file; only Bypass is a port.
 */
#include "ladspa_min.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hurukey_dsp.h"
#include "hurukey_shared.h"
#include "glue_ladspa.h"

#define HUK_CHUNK 512
#define HUK_UNIQUE_ID 23001

typedef struct {
    HukState dsp;
    GlueSpec spec_in, spec_out;
    HurukeyShared *shared;
    char *shared_path;
    unsigned long fs;
    int ch;
    int ready;
    int bypassed;
    LADSPA_Data *port[8];
    float *in_copy, *mono_in, *mono_out;
    double in_sq, out_sq;
    int meter_frames;
    float in_bins[HUK_BINS], out_bins[HUK_BINS];
    int bins_valid, has_level;
    float in_level_db, out_level_db;
    unsigned last_seq;
    unsigned long long frames;
    HukParams preset_block;
    float block_lim_db; /* worst limiter GR over the chunks of one run() */
} Plugin;

static char *shared_path_new(void)
{
    char buf[512];
    if (hurukey_shared_default_path(buf, sizeof(buf)) != 0) return NULL;
    return strdup(buf);
}

static void attach_shared(Plugin *p)
{
    if (!p->shared_path) return;
    p->shared = hurukey_shared_open(p->shared_path, 1);
    if (p->shared && hurukey_shared_initialised(p->shared)) {
        HukParams pr;
        if (hurukey_shared_read_params(p->shared, &pr)) {
            huk_dsp_set_params(&p->dsp, &pr);
            p->preset_block = pr;
        }
        unsigned s = __atomic_load_n(&p->shared->seq, __ATOMIC_ACQUIRE);
        p->last_seq = (s & 1u) ? s - 1u : s;
    }
}

static void publish(Plugin *p)
{
    HurukeyShared *sh = p->shared;
    if (!sh) return;
    unsigned s = __atomic_load_n(&sh->pseq, __ATOMIC_RELAXED);
    __atomic_store_n(&sh->pseq, s + 1, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    sh->running = 1;
    sh->bypassed = p->bypassed;
    sh->frames = p->frames;
    if (p->has_level) {
        sh->in_level_db = p->in_level_db;
        sh->out_level_db = p->out_level_db;
        p->has_level = 0;
    }
    sh->lim_gain_db = p->block_lim_db;
    sh->voices = huk_dsp_active_voices(&p->dsp);
    sh->lfo_value = (double)p->dsp.lfo_value;
    sh->arp_note = p->dsp.arp_note;
    sh->arp_held = p->dsp.arp_held_len;
    if (p->bins_valid) {
        memcpy(sh->in_bins_db, p->in_bins, sizeof(p->in_bins));
        memcpy(sh->out_bins_db, p->out_bins, sizeof(p->out_bins));
        p->bins_valid = 0;
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&sh->pseq, s + 2, __ATOMIC_RELEASE);
    p->block_lim_db = 0.0f;
}

/* glue_ladspa passes its dsp pointer; Plugin starts with HukState dsp, so the
 * same pointer addresses the Plugin and lets us drain the MIDI event ring. */
static void huk_process_adapter(void *dsp, float *buf, int n)
{
    Plugin *p = (Plugin *)dsp;
    if (p->shared) {
        HukEvent ev;
        for (int i = 0; i < 256; ++i) {
            if (!hurukey_shared_pop_event(p->shared, &ev)) break;
            huk_dsp_event(&p->dsp, &ev);
        }
    }
    huk_dsp_process(&p->dsp, buf, n);
    if (p->dsp.lim_gr_db < p->block_lim_db) p->block_lim_db = p->dsp.lim_gr_db;
}

static void huk_apply_rt_adapter(void *dsp, const void *preset)
{
    HukState *st = (HukState *)dsp;
    huk_dsp_set_params(st, (const HukParams *)preset);
}

static void huk_publish_adapter(void *ctx)
{
    publish((Plugin *)ctx);
}

static LADSPA_Handle huk_instantiate(const LADSPA_Descriptor *d, unsigned long SampleRate)
{
    (void)d;
    Plugin *p = (Plugin *)calloc(1, sizeof(Plugin));
    if (!p) return NULL;
    p->fs = SampleRate ? SampleRate : 48000;
    p->ch = 2;
    huk_dsp_init(&p->dsp, (int)p->fs, 2);
    if (!p->dsp.inited) { huk_dsp_free(&p->dsp); free(p); return NULL; }
    glue_spec_init(&p->spec_in, (int)p->fs, GLUE_FFT_N, HUK_BINS);
    glue_spec_init(&p->spec_out, (int)p->fs, GLUE_FFT_N, HUK_BINS);
    for (int b = 0; b < HUK_BINS; ++b) p->in_bins[b] = p->out_bins[b] = -120.0f;
    p->in_copy = (float *)calloc(HUK_CHUNK * 2, sizeof(float));
    p->mono_in = (float *)calloc(HUK_CHUNK, sizeof(float));
    p->mono_out = (float *)calloc(HUK_CHUNK, sizeof(float));
    if (!p->in_copy || !p->mono_in || !p->mono_out) {
        huk_dsp_free(&p->dsp);
        free(p->in_copy); free(p->mono_in); free(p->mono_out); free(p);
        return NULL;
    }
    p->shared_path = shared_path_new();
    attach_shared(p);
    return p;
}

static void huk_connect_port(LADSPA_Handle inst, unsigned long port, LADSPA_Data *data)
{
    Plugin *p = (Plugin *)inst;
    if (p && port < 8) p->port[port] = data;
}

static void huk_activate(LADSPA_Handle inst)
{
    Plugin *p = (Plugin *)inst;
    if (!p) return;
    if (p->shared) hurukey_shared_close(p->shared);
    p->shared = NULL;
    p->last_seq = 0;
    attach_shared(p);
    p->ready = 1;
}

static void huk_run(LADSPA_Handle inst, unsigned long SampleCount)
{
    Plugin *p = (Plugin *)inst;
    if (!p) return;
    LADSPA_Data *inL = p->port[0], *inR = p->port[1];
    LADSPA_Data *outL = p->port[2], *outR = p->port[3];
    LADSPA_Data *bypass = p->port[4];
    if (!inL || !inR || !outL || !outR) return;
    const int byp = bypass && *bypass > 0.5f;
    p->bypassed = byp;

    if (byp && p->shared) {
        /* Bypassed, the glue loop never calls the process adapter, so MIDI
         * events would otherwise pile up (256 max, the rest dropped —
         * possibly note-offs) and fire as a stale burst on un-bypass.
         * Drain and discard them while bypassed. */
        HukEvent ev;
        for (int i = 0; i < 256; ++i) {
            if (!hurukey_shared_pop_event(p->shared, &ev)) break;
        }
    }

    GlueShared g;
    glue_shared_desc(&g, p->shared, HUK_SHARED_SIZE, HUK_SHARED_MAGIC, HUK_SCHEMA,
                     offsetof(HurukeyShared, params), sizeof(HukParams),
                     offsetof(HurukeyShared, magic), offsetof(HurukeyShared, schema),
                     offsetof(HurukeyShared, seq), offsetof(HurukeyShared, pseq));

    GlueLadspa gl = {
        .dsp = &p->dsp,
        .spec_in = &p->spec_in,
        .spec_out = &p->spec_out,
        .shared = p->shared ? &g : NULL,
        .in_buf = p->in_copy,
        .mono_in = p->mono_in,
        .mono_out = p->mono_out,
        .in_bins = p->in_bins,
        .out_bins = p->out_bins,
        .preset_buf = &p->preset_block,
        .preset_size = sizeof(HukParams),
        .last_seq = &p->last_seq,
        .frames = &p->frames,
        .bins_valid = &p->bins_valid,
        .has_level = &p->has_level,
        .in_sq = &p->in_sq,
        .out_sq = &p->out_sq,
        .meter_frames = &p->meter_frames,
        .in_level_db = &p->in_level_db,
        .out_level_db = &p->out_level_db,
        .bypassed = &p->bypassed,
        .bypass_port = bypass ? (float *)bypass : NULL,
        .chunk = HUK_CHUNK,
        .process = huk_process_adapter,
        .apply_rt = huk_apply_rt_adapter,
        .publish = huk_publish_adapter,
        .publish_ctx = p,
    };
    glue_ladspa_run(&gl, inL, inR, outL, outR, SampleCount);
}

static void huk_deactivate(LADSPA_Handle inst)
{
    Plugin *p = (Plugin *)inst;
    if (p && p->shared) {
        unsigned s = __atomic_load_n(&p->shared->pseq, __ATOMIC_RELAXED);
        __atomic_store_n(&p->shared->pseq, s + 1, __ATOMIC_RELEASE);
        p->shared->running = 0;
        __atomic_store_n(&p->shared->pseq, s + 2, __ATOMIC_RELEASE);
    }
}

static void huk_cleanup(LADSPA_Handle inst)
{
    Plugin *p = (Plugin *)inst;
    if (!p) return;
    if (p->shared) hurukey_shared_close(p->shared);
    huk_dsp_free(&p->dsp);
    free(p->shared_path);
    free(p->in_copy);
    free(p->mono_in);
    free(p->mono_out);
    free(p);
}

static const LADSPA_PortDescriptor kPortDesc[5] = {
    LADSPA_PORT_INPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_INPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_OUTPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_OUTPUT | LADSPA_PORT_AUDIO,
    LADSPA_PORT_INPUT | LADSPA_PORT_CONTROL,
};

static const char *const kPortNames[5] = {
    "Input L", "Input R", "Output L", "Output R", "Bypass"
};

static const LADSPA_PortRangeHint kPortHints[5] = {
    { 0, 0.0f, 0.0f },
    { 0, 0.0f, 0.0f },
    { 0, 0.0f, 0.0f },
    { 0, 0.0f, 0.0f },
    { LADSPA_HINT_BOUNDED_BELOW | LADSPA_HINT_BOUNDED_ABOVE |
      LADSPA_HINT_INTEGER | LADSPA_HINT_DEFAULT_0, 0.0f, 1.0f },
};

static const LADSPA_Descriptor kDesc = {
    HUK_UNIQUE_ID,
    "hurukey_synth",
    LADSPA_PROPERTY_HARD_RT_CAPABLE,
    "huruKey polyphonic synth",
    "Huru",
    "MIT",
    5,
    kPortDesc,
    (const char **)kPortNames,
    kPortHints,
    NULL,
    huk_instantiate,
    huk_connect_port,
    huk_activate,
    huk_run,
    NULL,
    NULL,
    huk_deactivate,
    huk_cleanup,
};

const LADSPA_Descriptor *ladspa_descriptor(unsigned long index)
{
    return index == 0 ? &kDesc : NULL;
}
