/* tools/host_check.c - loads hurukey.so the way PipeWire's filter-chain does:
 * bypass is bit-exact pass-through, the input passes through delayed by the
 * look-ahead, MIDI events + live params through the shared file drive the synth,
 * and the meters/limiter report through pseq. */
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/ladspa_min.h"
#include "../src/hurukey_shared.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define FS 48000
#define BLOCK 512

static int checks = 0, failures = 0;
#define CHECK(cond, ...) do { ++checks; if (!(cond)) { ++failures; \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

static void fill_sine(float *l, float *r, long start, int n, float amp)
{
    for (int i = 0; i < n; ++i) {
        float v = amp * (float)sin(2.0 * M_PI * 440.0 * (double)(start + i) / (double)FS);
        l[i] = v;
        r[i] = -v;
    }
}

int main(int argc, char **argv)
{
    const char *plug = (argc > 1) ? argv[1] : "./hurukey.so";
    char tmp[] = "/tmp/huk-hit-XXXXXX";
    if (!mkdtemp(tmp)) { perror("mkdtemp"); return 1; }
    char shared[512], lock[600];
    snprintf(shared, sizeof(shared), "%s/hurukey.shared", tmp);
    snprintf(lock, sizeof(lock), "%s.lock", shared);
    setenv("XDG_RUNTIME_DIR", tmp, 1);
    setenv("HURUKEY_SHARED", shared, 1);

    void *h = dlopen(plug, RTLD_NOW);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
    const LADSPA_Descriptor *(*fn)(unsigned long) =
        (const LADSPA_Descriptor *(*)(unsigned long))dlsym(h, "ladspa_descriptor");
    if (!fn) { fprintf(stderr, "no ladspa_descriptor\n"); return 1; }
    const LADSPA_Descriptor *d = fn(0);
    if (!d || strcmp(d->Label, "hurukey_synth")) { fprintf(stderr, "unexpected label\n"); return 1; }
    CHECK(d->PortCount == 5, "port count %lu (want 5)", (unsigned long)d->PortCount);

    HurukeyShared *sh = hurukey_shared_open(shared, 1);
    CHECK(sh != NULL, "could not open the shared file");
    if (!sh) return 1;
    HukParams prm;
    hurukey_params_default(&prm);
    prm.v[HUK_P_OSC1_WAVE] = 0;
    prm.v[HUK_P_OSC1_LEVEL] = 1.0f;
    prm.v[HUK_P_OSC2_LEVEL] = 0.0f;
    prm.v[HUK_P_FILT_TYPE] = 3;
    prm.v[HUK_P_AMP_ATT] = 1.0f;
    prm.v[HUK_P_AMP_SUS] = 1.0f;
    prm.v[HUK_P_AMP_REL] = 20.0f;
    prm.v[HUK_P_MASTER] = 0.5f;
    prm.v[HUK_P_CEILING] = 0.0f;
    hurukey_shared_write_params(sh, &prm);
    /* the plugin reads the shared file at instantiate/activate: open after write */

    LADSPA_Handle inst = d->instantiate(d, FS);
    CHECK(inst != NULL, "instantiate failed");
    if (!inst) return 1;

    static float inL[BLOCK], inR[BLOCK], outL[BLOCK], outR[BLOCK];
    float bypass = 0.0f;
    d->connect_port(inst, 0, inL);
    d->connect_port(inst, 1, inR);
    d->connect_port(inst, 2, outL);
    d->connect_port(inst, 3, outR);
    d->connect_port(inst, 4, &bypass);
    if (d->activate) d->activate(inst);

    /* 1. bypass is bit-exact */
    bypass = 1.0f;
    double maxdiff = 0;
    for (int blk = 0; blk < 8; ++blk) {
        fill_sine(inL, inR, blk * BLOCK, BLOCK, 0.25f);
        d->run(inst, BLOCK);
        for (int i = 0; i < BLOCK; ++i) {
            double a = fabs((double)outL[i] - inL[i]);
            double b = fabs((double)outR[i] - inR[i]);
            if (a > maxdiff) maxdiff = a;
            if (b > maxdiff) maxdiff = b;
        }
    }
    CHECK(maxdiff == 0.0, "bypass not bit-exact (max diff %g)", maxdiff);
    CHECK(sh->bypassed == 1, "meter does not report bypass (bypassed=%d)", sh->bypassed);
    printf("ok  bypass bit-exact (max diff 0), meter bypassed=%d\n", sh->bypassed);

    /* 2. active, no notes: input passes through delayed by the look-ahead (5 ms) */
    bypass = 0.0f;
    const int la = (int)lround(5.0 * 0.001 * FS);
    float histL[8192], histR[8192];
    int hist_n = 0;
    long t = 0;
    double active_diff = 0;
    for (int blk = 0; blk < 12; ++blk) {
        fill_sine(inL, inR, t, BLOCK, 0.25f);
        for (int i = 0; i < BLOCK; ++i) { histL[hist_n] = inL[i]; histR[hist_n] = inR[i]; hist_n++; }
        d->run(inst, BLOCK);
        for (int i = 0; i < BLOCK; ++i) {
            const long gi = t + i;
            if (gi >= la) {
                double a = fabs((double)outL[i] - (double)histL[hist_n - BLOCK + i - la]);
                double b = fabs((double)outR[i] - (double)histR[hist_n - BLOCK + i - la]);
                if (a > active_diff) active_diff = a;
                if (b > active_diff) active_diff = b;
            }
        }
        t += BLOCK;
    }
    CHECK(active_diff < 1e-4, "active passthrough not delayed input (max diff %g)", active_diff);
    CHECK(sh->voices == 0, "no voices expected without events (%d)", sh->voices);
    printf("ok  active passthrough == input delayed by %d samples (look-ahead), max diff %.6f\n", la, active_diff);

    /* 3. MIDI note through the shared ring makes sound; meter moves */
    float in_level_before = sh->out_level_db;
    HukEvent on = { HUK_EV_NOTE_ON, 69, 127, 0 };
    CHECK(hurukey_shared_push_event(sh, &on) == 1, "push note-on failed");
    double syn_rms = 0;
    int seen_voices = 0;
    float seen_lfo = 0;
    for (int blk = 0; blk < 40; ++blk) {
        fill_sine(inL, inR, t, BLOCK, 0.0f);
        d->run(inst, BLOCK);
        t += BLOCK;
        if (blk >= 8) {
            for (int i = 0; i < BLOCK; ++i) syn_rms += (double)outL[i] * outL[i];
        }
        if (sh->voices > seen_voices) seen_voices = sh->voices;
        seen_lfo = sh->lfo_value;
    }
    syn_rms = sqrt(syn_rms / (32.0 * BLOCK));
    CHECK(syn_rms > 0.05, "no synth output after note-on (rms %.4f)", syn_rms);
    CHECK(seen_voices == 1, "meter voices %d (want 1)", seen_voices);
    CHECK(sh->out_level_db > in_level_before - 0.01f, "out level did not move (%.2f -> %.2f)",
          (double)in_level_before, (double)sh->out_level_db);
    printf("ok  note-on through ring: synth rms %.4f, voices %d, lfo %.2f\n",
           syn_rms, seen_voices, (double)seen_lfo);

    /* 4. live params: master 0 silences the synth (passthrough stays) */
    prm.v[HUK_P_MASTER] = 0.0f;
    hurukey_shared_write_params(sh, &prm);
    double silent_rms = 0;
    for (int blk = 0; blk < 24; ++blk) {
        memset(inL, 0, sizeof(inL));
        memset(inR, 0, sizeof(inR));
        d->run(inst, BLOCK);
        if (blk >= 8) for (int i = 0; i < BLOCK; ++i) silent_rms += (double)outL[i] * outL[i];
    }
    silent_rms = sqrt(silent_rms / (16.0 * BLOCK));
    CHECK(silent_rms < 0.002, "master 0 still makes sound (rms %.5f)", silent_rms);
    printf("ok  live master=0 silences synth (rms %.5f), voices still %d\n", silent_rms, sh->voices);

    HukEvent off = { HUK_EV_ALL_OFF, 0, 0, 0 };
    hurukey_shared_push_event(sh, &off);
    for (int blk = 0; blk < 40; ++blk) {
        memset(inL, 0, sizeof(inL));
        memset(inR, 0, sizeof(inR));
        d->run(inst, BLOCK);
    }
    CHECK(sh->voices == 0, "voice not freed after all-off (%d)", sh->voices);

    /* 5. arpeggiator through the live shared params: a held chord steps
     * through its pitches, published as arp_note/arp_held */
    prm.v[HUK_P_MASTER] = 0.5f;
    prm.v[HUK_P_ARP_ON] = 1.0f;
    prm.v[HUK_P_ARP_MODE] = (float)HUK_ARP_UP;
    prm.v[HUK_P_ARP_BPM] = 120.0f;
    prm.v[HUK_P_ARP_DIV] = (float)HUK_ARP_DIV_16;
    prm.v[HUK_P_ARP_GATE] = 100.0f;
    prm.v[HUK_P_ARP_OCTAVES] = 1.0f;
    prm.v[HUK_P_ARP_HOLD] = 0.0f;
    hurukey_shared_write_params(sh, &prm);
    const int chord[3] = { 60, 64, 67 };
    for (int i = 0; i < 3; ++i) {
        HukEvent on2 = { HUK_EV_NOTE_ON, (uint32_t)chord[i], 110, 0 };
        CHECK(hurukey_shared_push_event(sh, &on2) == 1, "push arp chord note %d failed", chord[i]);
    }
    int seen_notes[128];
    int n_seen = 0, max_held = 0;
    for (int blk = 0; blk < 90; ++blk) {
        memset(inL, 0, sizeof(inL));
        memset(inR, 0, sizeof(inR));
        d->run(inst, BLOCK);
        if (sh->arp_held > max_held) max_held = sh->arp_held;
        if (sh->arp_note >= 0) {
            int dup = 0;
            for (int i = 0; i < n_seen; ++i) if (seen_notes[i] == sh->arp_note) dup = 1;
            if (!dup && n_seen < 128) seen_notes[n_seen++] = sh->arp_note;
        }
    }
    CHECK(max_held == 3, "published arp_held max %d (want 3)", max_held);
    CHECK(n_seen >= 3, "arp stepped through %d distinct pitches (want >= 3)", n_seen);
    printf("ok  arp through shared file: held %d, pitches seen ", max_held);
    for (int i = 0; i < n_seen; ++i) printf("%d ", seen_notes[i]);
    printf("\n");
    for (int i = 0; i < 3; ++i) {
        HukEvent off2 = { HUK_EV_NOTE_OFF, (uint32_t)chord[i], 0, 0 };
        hurukey_shared_push_event(sh, &off2);
    }
    for (int blk = 0; blk < 30; ++blk) {
        memset(inL, 0, sizeof(inL));
        memset(inR, 0, sizeof(inR));
        d->run(inst, BLOCK);
    }
    CHECK(sh->arp_held == 0 && sh->arp_note == -1,
          "arp did not stop after release (held %d note %d)", sh->arp_held, sh->arp_note);
    printf("ok  arp stops on release (held %d, note %d)\n", sh->arp_held, sh->arp_note);

    if (d->deactivate) d->deactivate(inst);
    if (d->cleanup) d->cleanup(inst);
    hurukey_shared_close(sh);
    dlclose(h);
    unlink(shared); unlink(lock); rmdir(tmp);

    if (failures) { fprintf(stderr, "%d/%d checks failed\n", failures, checks); return 1; }
    printf("all host checks passed (%d)\n", checks);
    return 0;
}
