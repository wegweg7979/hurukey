/* tools/synth_harness.c - numeric checks for the hurukey synth core. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/hurukey_dsp.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int checks = 0, failures = 0;
#define CHECK(cond, ...) do { ++checks; if (!(cond)) { ++failures; \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

static void base_params(HukParams *p)
{
    hurukey_params_default(p);
    p->v[HUK_P_OSC1_WAVE] = 0; /* sine */
    p->v[HUK_P_OSC1_LEVEL] = 1.0f;
    p->v[HUK_P_OSC2_LEVEL] = 0.0f;
    p->v[HUK_P_FILT_TYPE] = 3; /* off */
    p->v[HUK_P_FILT_ENV_AMT] = 0.0f;
    p->v[HUK_P_AMP_ATT] = 1.0f;
    p->v[HUK_P_AMP_DEC] = 5.0f;
    p->v[HUK_P_AMP_SUS] = 1.0f;
    p->v[HUK_P_AMP_REL] = 20.0f;
    p->v[HUK_P_FILT_ATT] = 1.0f;
    p->v[HUK_P_FILT_DEC] = 5.0f;
    p->v[HUK_P_FILT_SUS] = 1.0f;
    p->v[HUK_P_FILT_REL] = 20.0f;
    p->v[HUK_P_LFO_PITCH] = 0.0f;
    p->v[HUK_P_LFO_CUTOFF] = 0.0f;
    p->v[HUK_P_MASTER] = 0.5f;
    p->v[HUK_P_CEILING] = 0.0f;
}

typedef struct {
    float *l, *r;
    int frames;
} Rec;

static Rec render(HukState *st, int frames, int fs)
{
    Rec out;
    out.frames = frames;
    out.l = (float *)calloc((size_t)frames, sizeof(float));
    out.r = (float *)calloc((size_t)frames, sizeof(float));
    float *buf = (float *)calloc(1024 * 2, sizeof(float));
    int done = 0;
    while (done < frames) {
        int n = frames - done;
        if (n > 1024) n = 1024;
        memset(buf, 0, (size_t)n * 2 * sizeof(float));
        huk_dsp_process(st, buf, n);
        for (int i = 0; i < n; ++i) {
            out.l[done + i] = buf[2 * i];
            out.r[done + i] = buf[2 * i + 1];
        }
        done += n;
    }
    free(buf);
    (void)fs;
    return out;
}

static void rec_free(Rec *r) { free(r->l); free(r->r); r->l = r->r = NULL; }

static double rms(const float *x, int from, int to)
{
    double s = 0;
    int n = 0;
    for (int i = from; i < to; ++i) { s += (double)x[i] * x[i]; ++n; }
    return n > 0 ? sqrt(s / n) : 0.0;
}

static double peak(const float *x, int n)
{
    double p = 0;
    for (int i = 0; i < n; ++i) { double a = fabs(x[i]); if (a > p) p = a; }
    return p;
}

static int all_finite(const float *x, int n)
{
    for (int i = 0; i < n; ++i) if (!isfinite(x[i])) return 0;
    return 1;
}

/* frequency from positive-going zero crossings */
static double zc_freq(const float *x, int from, int to, int fs)
{
    int crosses = 0;
    for (int i = from + 1; i < to; ++i)
        if (x[i - 1] <= 0.0f && x[i] > 0.0f) crosses++;
    return (double)crosses * (double)fs / (double)(to - from);
}

static void note_on(HukState *st, int note, int vel)
{
    HukEvent e = { HUK_EV_NOTE_ON, (uint32_t)note, (uint32_t)vel, 0 };
    huk_dsp_event(st, &e);
}

static void note_off(HukState *st, int note)
{
    HukEvent e = { HUK_EV_NOTE_OFF, (uint32_t)note, 0, 0 };
    huk_dsp_event(st, &e);
}

/* Arp test patch: 120 BPM, 1/16 steps (6000 samples at 48 kHz), gate 100%. */
static void arp_params(HukParams *p, int mode, int octaves, int hold, int gate)
{
    base_params(p);
    p->v[HUK_P_ARP_ON] = 1.0f;
    p->v[HUK_P_ARP_MODE] = (float)mode;
    p->v[HUK_P_ARP_BPM] = 120.0f;
    p->v[HUK_P_ARP_DIV] = (float)HUK_ARP_DIV_16;
    p->v[HUK_P_ARP_GATE] = (float)gate;
    p->v[HUK_P_ARP_OCTAVES] = (float)octaves;
    p->v[HUK_P_ARP_HOLD] = (float)hold;
}

/* Render n steps, collecting the triggered pitch after each step boundary. */
static void collect_steps(HukState *st, int fs, int step_frames, int n, int *out)
{
    for (int i = 0; i < n; ++i) {
        Rec r = render(st, step_frames, fs);
        rec_free(&r);
        out[i] = st->arp_trig_note;
    }
}

int main(void)
{
    const int fs = 48000;

    /* 1. sine pitch accuracy */
    {
        HukState st;
        HukParams p;
        base_params(&p);
        huk_dsp_init(&st, fs, 2);
        huk_dsp_set_params(&st, &p);
        note_on(&st, 69, 127);
        Rec r = render(&st, fs, fs);
        double f = zc_freq(r.l, fs / 5, fs, fs);
        CHECK(fabs(f - 440.0) < 4.0, "sine A4 frequency %.1f Hz (want 440)", f);
        double pk = peak(r.l + fs / 5, fs - fs / 5);
        CHECK(pk > 0.23 && pk < 0.27, "sine peak %.3f (want ~0.25)", pk);
        printf("ok  sine A4 %.1f Hz, peak %.3f\n", f, pk);
        rec_free(&r);
        huk_dsp_free(&st);
    }

    /* 2. square wave shape */
    {
        HukState st;
        HukParams p;
        base_params(&p);
        p.v[HUK_P_OSC1_WAVE] = 1;
        p.v[HUK_P_MASTER] = 1.0f;
        huk_dsp_init(&st, fs, 2);
        huk_dsp_set_params(&st, &p);
        note_on(&st, 69, 127);
        Rec r = render(&st, fs, fs);
        int from = fs / 5, n = fs - from, hi = 0;
        for (int i = from; i < fs; ++i) if (fabs(r.l[i]) > 0.40f) hi++;
        double frac = (double)hi / n;
        CHECK(frac > 0.9, "square is flat-topped (%.2f of samples > 0.4)", frac);
        double rm = rms(r.l, from, fs);
        CHECK(rm > 0.42 && rm < 0.52, "square rms %.3f (want ~0.5)", rm);
        printf("ok  square wave: %.0f%% flat, rms %.3f\n", frac * 100.0, rm);
        rec_free(&r);
        huk_dsp_free(&st);
    }

    /* 3. envelope: attack ramps, release silences */
    {
        HukState st;
        HukParams p;
        base_params(&p);
        p.v[HUK_P_AMP_ATT] = 100.0f;
        p.v[HUK_P_AMP_REL] = 100.0f;
        p.v[HUK_P_AMP_SUS] = 0.5f;
        huk_dsp_init(&st, fs, 2);
        huk_dsp_set_params(&st, &p);
        note_on(&st, 69, 127);
        Rec r = render(&st, fs * 2, fs);
        const double early = rms(r.l, fs / 100, fs * 3 / 100);  /* 10..30 ms */
        const double late = rms(r.l, fs / 2, fs);                /* 0.5..1 s */
        CHECK(late > early * 1.8, "attack ramps up (early %.4f, late %.4f)", early, late);
        note_off(&st, 69);
        Rec rel = render(&st, fs, fs);
        const double tail = rms(rel.l, fs * 8 / 10, fs);
        CHECK(tail < 1e-4, "release reaches silence (tail rms %.6f)", tail);
        CHECK(huk_dsp_active_voices(&st) == 0, "voice freed after release (%d)", huk_dsp_active_voices(&st));
        printf("ok  envelope: attack ramps, release silent, voice freed\n");
        rec_free(&r);
        rec_free(&rel);
        huk_dsp_free(&st);
    }

    /* 4. filter: low-pass attenuates a tone above cutoff */
    {
        HukState st_closed, st_open;
        HukParams pc, po;
        base_params(&pc);
        pc.v[HUK_P_FILT_TYPE] = 0;
        pc.v[HUK_P_CUTOFF] = 200.0f;
        pc.v[HUK_P_RESONANCE] = 0.707f;
        po = pc;
        po.v[HUK_P_CUTOFF] = 20000.0f;
        huk_dsp_init(&st_closed, fs, 2);
        huk_dsp_init(&st_open, fs, 2);
        huk_dsp_set_params(&st_closed, &pc);
        huk_dsp_set_params(&st_open, &po);
        note_on(&st_closed, 81, 127); /* A5 880 Hz */
        note_on(&st_open, 81, 127);
        Rec rc = render(&st_closed, fs, fs);
        Rec ro = render(&st_open, fs, fs);
        const double ac = rms(rc.l, fs / 4, fs);
        const double ao = rms(ro.l, fs / 4, fs);
        CHECK(ac < ao * 0.35, "LP 200 Hz attenuates 880 Hz (closed %.4f, open %.4f)", ac, ao);
        printf("ok  filter LP 200 Hz cuts 880 Hz by %.1f dB\n", 20.0 * log10(ac / ao));
        rec_free(&rc);
        rec_free(&ro);
        huk_dsp_free(&st_closed);
        huk_dsp_free(&st_open);
    }

    /* 5. limiter holds the ceiling, passthrough untouched, GR reported */
    {
        HukState st;
        HukParams p;
        base_params(&p);
        p.v[HUK_P_MASTER] = 1.0f;
        p.v[HUK_P_CEILING] = -6.0f; /* 0.5012 */
        p.v[HUK_P_OSC1_LEVEL] = 1.0f;
        p.v[HUK_P_OSC2_LEVEL] = 1.0f;
        p.v[HUK_P_OSC2_WAVE] = 1;
        p.v[HUK_P_AMP_SUS] = 1.0f;
        p.v[HUK_P_AMP_ATT] = 1.0f;
        huk_dsp_init(&st, fs, 2);
        huk_dsp_set_params(&st, &p);
        for (int n = 48; n < 56; ++n) note_on(&st, n, 127);
        Rec r = render(&st, fs, fs);
        const float ceil_lin = (float)pow(10.0, -6.0 / 20.0);
        const double pk = peak(r.l, fs);
        CHECK(pk <= ceil_lin + 1e-4, "limiter peak %.4f exceeds ceiling %.4f", pk, ceil_lin);
        double worst = 0.0f;
        (void)worst;
        CHECK(st.lim_gr_db < -0.5f, "limiter reports reduction (%.2f dB)", (double)st.lim_gr_db);
        CHECK(all_finite(r.l, fs) && all_finite(r.r, fs), "limiter output finite");
        printf("ok  limiter: peak %.4f <= ceiling %.4f, GR %.1f dB\n", pk, ceil_lin, (double)st.lim_gr_db);
        rec_free(&r);
        huk_dsp_free(&st);

        /* passthrough: fresh state, no notes, input comes out delayed by the
         * look-ahead limiter and otherwise unchanged */
        HukState pt;
        HukParams pp;
        base_params(&pp);
        pp.v[HUK_P_CEILING] = 0.0f;
        huk_dsp_init(&pt, fs, 2);
        huk_dsp_set_params(&pt, &pp);
        const int la = (int)lround(5.0 * 0.001 * fs);
        static float in[2 * 1024];
        static float hist[21000];
        int hn = 0;
        double maxdiff = 0;
        long t = 0;
        for (int blk = 0; blk < 20; ++blk) {
            for (int i = 0; i < 1024; ++i) {
                float v = 0.25f * (float)sin(2.0 * M_PI * 440.0 * (t + i) / fs);
                in[2 * i] = v;
                in[2 * i + 1] = -v;
                hist[hn++] = v;
            }
            huk_dsp_process(&pt, in, 1024);
            for (int i = 0; i < 1024; ++i) {
                long gi = t + i;
                if (gi >= la) {
                    double d = fabs((double)in[2 * i] - (double)hist[hn - 1024 + i - la]);
                    if (d > maxdiff) maxdiff = d;
                }
            }
            t += 1024;
        }
        CHECK(maxdiff < 1e-4, "passthrough not delayed input (max diff %.6f)", maxdiff);
        printf("ok  passthrough: input delayed by %d samples, max diff %.6f\n", la, maxdiff);
        huk_dsp_free(&pt);
    }

    /* 6. polyphony, stealing, sustain */
    {
        HukState st;
        HukParams p;
        base_params(&p);
        huk_dsp_init(&st, fs, 2);
        huk_dsp_set_params(&st, &p);
        for (int n = 60; n < 68; ++n) note_on(&st, n, 100);
        Rec r = render(&st, 4096, fs);
        rec_free(&r);
        CHECK(huk_dsp_active_voices(&st) == 8, "8 voices active (%d)", huk_dsp_active_voices(&st));
        note_on(&st, 90, 100);
        note_on(&st, 91, 100);
        Rec r2 = render(&st, 4096, fs);
        rec_free(&r2);
        CHECK(huk_dsp_active_voices(&st) == 8, "voice stealing keeps 8 (%d)", huk_dsp_active_voices(&st));
        /* sustain: pedal down, release every key -> voices stay; pedal up -> all free */
        HukEvent cc_on = { HUK_EV_CONTROL, 64, 127, 0 };
        huk_dsp_event(&st, &cc_on);
        for (int n = 60; n < 92; ++n) note_off(&st, n);
        Rec r3 = render(&st, 4096, fs);
        rec_free(&r3);
        CHECK(huk_dsp_active_voices(&st) == 8, "sustain holds released notes (%d)", huk_dsp_active_voices(&st));
        HukEvent cc_off = { HUK_EV_CONTROL, 64, 0, 0 };
        huk_dsp_event(&st, &cc_off);
        Rec r4 = render(&st, fs, fs);
        rec_free(&r4);
        CHECK(huk_dsp_active_voices(&st) == 0, "sustain up releases everything (%d)", huk_dsp_active_voices(&st));
        printf("ok  polyphony 8, steal, sustain pedal\n");
        huk_dsp_free(&st);
    }

    /* 7. LFO pitch modulation actually bends the pitch */
    {
        HukState st;
        HukParams p;
        base_params(&p);
        p.v[HUK_P_LFO_WAVE] = 0;
        p.v[HUK_P_LFO_RATE] = 1.0f;
        p.v[HUK_P_LFO_PITCH] = 1200.0f; /* +-1 octave */
        huk_dsp_init(&st, fs, 2);
        huk_dsp_set_params(&st, &p);
        note_on(&st, 69, 127);
        Rec r = render(&st, fs, fs); /* LFO starts at 0, peaks at 0.25 s */
        const double f_early = zc_freq(r.l, fs / 100, fs / 10, fs);
        const double f_peak = zc_freq(r.l, fs / 5, fs * 3 / 10, fs);
        CHECK(f_peak > f_early * 1.3, "LFO vibrato raises pitch (early %.0f, peak %.0f)", f_early, f_peak);
        printf("ok  LFO pitch: %.0f Hz early -> %.0f Hz at peak\n", f_early, f_peak);
        rec_free(&r);
        huk_dsp_free(&st);
    }

    /* 8. sample rates */
    {
        const int rates[] = { 44100, 48000, 96000, 192000 };
        for (size_t i = 0; i < 4; ++i) {
            HukState st;
            HukParams p;
            base_params(&p);
            p.v[HUK_P_FILT_TYPE] = 0;
            p.v[HUK_P_CUTOFF] = 1000.0f;
            huk_dsp_init(&st, rates[i], 2);
            huk_dsp_set_params(&st, &p);
            note_on(&st, 69, 120);
            Rec r = render(&st, rates[i] / 2, rates[i]);
            double rm = rms(r.l, rates[i] / 4, rates[i] / 2);
            CHECK(rm > 0.05 && all_finite(r.l, rates[i] / 2), "rate %d rms %.4f finite", rates[i], rm);
            rec_free(&r);
            huk_dsp_free(&st);
        }
        printf("ok  44.1 / 48 / 96 / 192 kHz\n");
    }

    /* 9. garbage input (NaN/Inf) stays finite */
    {
        HukState st;
        HukParams p;
        base_params(&p);
        p.v[HUK_P_FILT_TYPE] = 0;
        p.v[HUK_P_CUTOFF] = 500.0f;
        p.v[HUK_P_RESONANCE] = 12.0f;
        huk_dsp_init(&st, fs, 2);
        huk_dsp_set_params(&st, &p);
        note_on(&st, 64, 127);
        float buf[2 * 256];
        for (int i = 0; i < 512; ++i) buf[i] = (i == 3) ? NAN : ((i == 7) ? INFINITY : 0.1f);
        huk_dsp_process(&st, buf, 256);
        CHECK(all_finite(buf, 512), "NaN/Inf input produced non-finite output");
        HukEvent off = { HUK_EV_ALL_OFF, 0, 0, 0 };
        huk_dsp_event(&st, &off);
        for (int i = 0; i < 512; ++i) buf[i] = 0.0f;
        for (int k = 0; k < 320; ++k) { huk_dsp_process(&st, buf, 256); if (!all_finite(buf, 512)) break; }
        CHECK(all_finite(buf, 512), "output became non-finite after NaN input");
        printf("ok  NaN/Inf resistant\n");
        huk_dsp_free(&st);
    }

    /* 10. pitch bend: smoothed (not snapped), reaches +2 st, channel-scoped */
    {
        HukState st;
        HukParams p;
        base_params(&p);
        huk_dsp_init(&st, fs, 2);
        huk_dsp_set_params(&st, &p);
        HukEvent bend = { HUK_EV_PITCH_BEND, 16383, 0, 0 };
        huk_dsp_event(&st, &bend);
        CHECK(st.bend_s[0] == 0.0f, "bend snapped instantly to %.3f", (double)st.bend_s[0]);
        note_on(&st, 69, 127);
        Rec r = render(&st, fs, fs);
        CHECK(st.bend_s[0] > 1.9f, "bend did not glide to target (%.3f st)", (double)st.bend_s[0]);
        const double f = zc_freq(r.l, fs / 5, fs, fs);
        CHECK(fabs(f - 493.9) < 5.0, "bent pitch %.1f Hz (want ~493.9, +2 st)", f);
        printf("ok  pitch bend: smoothed to %.2f st, %.1f Hz\n", (double)st.bend_s[0], f);
        rec_free(&r);
        huk_dsp_free(&st);

        /* bend on channel 3 must not affect a channel-0 note */
        HukState st2;
        huk_dsp_init(&st2, fs, 2);
        huk_dsp_set_params(&st2, &p);
        HukEvent bend3 = { HUK_EV_PITCH_BEND, 16383, 0, 3 };
        huk_dsp_event(&st2, &bend3);
        note_on(&st2, 69, 127);
        Rec r2 = render(&st2, fs / 2, fs);
        const double f2 = zc_freq(r2.l, fs / 10, fs / 2, fs);
        CHECK(fabs(f2 - 440.0) < 4.0, "ch3 bend leaked into ch0 note (%.1f Hz)", f2);
        CHECK(st2.bend_s[0] == 0.0f && st2.bend_s[3] > 1.9f,
              "bend state wrong channels (ch0 %.3f ch3 %.3f)",
              (double)st2.bend_s[0], (double)st2.bend_s[3]);
        printf("ok  pitch bend is per-channel (ch0 stays %.1f Hz)\n", f2);
        rec_free(&r2);
        huk_dsp_free(&st2);
    }

    /* 11. sustain pedal is per-channel */
    {
        HukState st;
        HukParams p;
        base_params(&p);
        huk_dsp_init(&st, fs, 2);
        huk_dsp_set_params(&st, &p);
        HukEvent pedal1 = { HUK_EV_CONTROL, 64, 127, 1 };
        huk_dsp_event(&st, &pedal1);
        note_on(&st, 60, 100);
        Rec r = render(&st, 2048, fs);
        rec_free(&r);
        note_off(&st, 60);
        Rec r2 = render(&st, 2048, fs);
        rec_free(&r2);
        CHECK(huk_dsp_active_voices(&st) == 0,
              "ch1 pedal held a ch0 note (%d voices)", huk_dsp_active_voices(&st));
        HukEvent pedal0 = { HUK_EV_CONTROL, 64, 127, 0 };
        huk_dsp_event(&st, &pedal0);
        note_on(&st, 60, 100);
        Rec r3 = render(&st, 2048, fs);
        rec_free(&r3);
        note_off(&st, 60);
        Rec r4 = render(&st, 2048, fs);
        rec_free(&r4);
        CHECK(huk_dsp_active_voices(&st) == 1,
              "ch0 pedal did not hold its note (%d voices)", huk_dsp_active_voices(&st));
        printf("ok  sustain pedal is per-channel\n");
        huk_dsp_free(&st);
    }

    /* 12. velocity scaling, osc2 detune octave, high-pass attenuation */
    {
        HukState st1, st2;
        HukParams p;
        base_params(&p);
        huk_dsp_init(&st1, fs, 2);
        huk_dsp_set_params(&st1, &p);
        note_on(&st1, 69, 127);
        Rec r1 = render(&st1, fs / 2, fs);
        huk_dsp_init(&st2, fs, 2);
        huk_dsp_set_params(&st2, &p);
        note_on(&st2, 69, 64);
        Rec r2 = render(&st2, fs / 2, fs);
        const double ratio = peak(r2.l, fs / 2) / peak(r1.l, fs / 2);
        CHECK(ratio > 0.66 && ratio < 0.76, "velocity 64/127 peak ratio %.3f (want ~0.71, sqrt curve)", ratio);
        printf("ok  velocity: 64 vs 127 peak ratio %.3f\n", ratio);
        rec_free(&r1);
        rec_free(&r2);
        huk_dsp_free(&st1);
        huk_dsp_free(&st2);

        HukState st3;
        HukParams pd = p;
        pd.v[HUK_P_OSC1_LEVEL] = 0.0f;
        pd.v[HUK_P_OSC2_WAVE] = 0;
        pd.v[HUK_P_OSC2_LEVEL] = 1.0f;
        pd.v[HUK_P_OSC2_DETUNE] = 12.0f;
        huk_dsp_init(&st3, fs, 2);
        huk_dsp_set_params(&st3, &pd);
        note_on(&st3, 69, 127);
        Rec r3 = render(&st3, fs, fs);
        const double f = zc_freq(r3.l, fs / 5, fs, fs);
        CHECK(fabs(f - 880.0) < 8.0, "osc2 +12 st detune %.1f Hz (want 880)", f);
        printf("ok  osc2 detune +12 st: %.1f Hz\n", f);
        rec_free(&r3);
        huk_dsp_free(&st3);

        HukState stc, sto;
        HukParams pc2 = p;
        pc2.v[HUK_P_FILT_TYPE] = 1; /* high-pass */
        pc2.v[HUK_P_CUTOFF] = 5000.0f;
        pc2.v[HUK_P_RESONANCE] = 0.707f;
        HukParams po2 = pc2;
        po2.v[HUK_P_FILT_TYPE] = 3;
        huk_dsp_init(&stc, fs, 2);
        huk_dsp_set_params(&stc, &pc2);
        huk_dsp_init(&sto, fs, 2);
        huk_dsp_set_params(&sto, &po2);
        note_on(&stc, 69, 127);
        note_on(&sto, 69, 127);
        Rec rc = render(&stc, fs, fs);
        Rec ro = render(&sto, fs, fs);
        const double ac = rms(rc.l, fs / 4, fs), ao = rms(ro.l, fs / 4, fs);
        CHECK(ac < ao * 0.35, "HP 5 kHz attenuates 440 Hz (closed %.4f open %.4f)", ac, ao);
        printf("ok  filter HP 5 kHz cuts 440 Hz by %.1f dB\n", 20.0 * log10(ac / ao));
        rec_free(&rc);
        rec_free(&ro);
        huk_dsp_free(&stc);
        huk_dsp_free(&sto);
    }

    /* 13. NaN params are clamped to defaults; poisoned smoother state recovers;
     *     release segment labelled N ms frees the voice in about N ms */
    {
        HukState st;
        HukParams p;
        base_params(&p);
        p.v[HUK_P_CUTOFF] = NAN;
        p.v[HUK_P_AMP_ATT] = INFINITY;
        p.v[HUK_P_MASTER] = NAN;
        huk_dsp_init(&st, fs, 2);
        huk_dsp_set_params(&st, &p);
        int all_finite_params = 1;
        for (int i = 0; i < HUK_PARAM_COUNT; ++i)
            if (!isfinite(st.prm.v[i])) all_finite_params = 0;
        CHECK(all_finite_params, "NaN/Inf params survived clamping");
        CHECK(st.prm.v[HUK_P_CUTOFF] == 3500.0f, "NaN cutoff became %.3f (want default 3500)",
              (double)st.prm.v[HUK_P_CUTOFF]);
        st.master_s = NAN;   /* simulate state poisoned before the clamp fix */
        st.cutoff_s = NAN;
        note_on(&st, 69, 127);
        Rec r = render(&st, fs / 2, fs);
        CHECK(isfinite(st.master_s) && isfinite(st.cutoff_s),
              "smoothed state stayed poisoned (master %.3f cutoff %.3f)",
              (double)st.master_s, (double)st.cutoff_s);
        CHECK(rms(r.l, fs / 10, fs / 2) > 0.05, "no sound after NaN recovery");
        printf("ok  NaN params/state recover to finite defaults\n");
        rec_free(&r);
        huk_dsp_free(&st);

        HukState st2;
        HukParams p2;
        base_params(&p2);
        p2.v[HUK_P_AMP_REL] = 100.0f;
        huk_dsp_init(&st2, fs, 2);
        huk_dsp_set_params(&st2, &p2);
        note_on(&st2, 69, 127);
        Rec r2 = render(&st2, fs / 10, fs);
        rec_free(&r2);
        note_off(&st2, 69);
        int freed_ms = -1;
        for (int k = 1; k <= 30; ++k) {
            Rec rb = render(&st2, 480, fs);
            rec_free(&rb);
            if (huk_dsp_active_voices(&st2) == 0) { freed_ms = k * 10; break; }
        }
        CHECK(freed_ms > 0 && freed_ms <= 300,
              "100 ms release freed voice at %d ms (want <=300)", freed_ms);
        printf("ok  envelope: 100 ms release frees voice at %d ms\n", freed_ms);
        huk_dsp_free(&st2);
    }

    /* 14. CC120 silences immediately; CC123 releases; CC7 gates the synth */
    {
        HukParams p;
        base_params(&p);
        p.v[HUK_P_AMP_REL] = 8000.0f; /* release tail would last seconds */

        HukState st120;
        huk_dsp_init(&st120, fs, 2);
        huk_dsp_set_params(&st120, &p);
        note_on(&st120, 69, 127);
        Rec r0 = render(&st120, 4800, fs);
        rec_free(&r0);
        HukEvent cc120 = { HUK_EV_CONTROL, 120, 0, 0 };
        huk_dsp_event(&st120, &cc120);
        Rec r120 = render(&st120, 4800, fs);
        const double tail120 = rms(r120.l, 2400, 4800);
        CHECK(tail120 < 1e-3, "CC120 did not silence immediately (tail rms %.5f)", tail120);
        CHECK(huk_dsp_active_voices(&st120) == 0, "CC120 left voices active");
        printf("ok  CC120 all-sound-off is immediate (tail rms %.5f)\n", tail120);
        rec_free(&r120);
        huk_dsp_free(&st120);

        HukState st123;
        huk_dsp_init(&st123, fs, 2);
        huk_dsp_set_params(&st123, &p);
        note_on(&st123, 69, 127);
        Rec r1 = render(&st123, 4800, fs);
        rec_free(&r1);
        HukEvent cc123 = { HUK_EV_CONTROL, 123, 0, 0 };
        huk_dsp_event(&st123, &cc123);
        Rec r123 = render(&st123, 4800, fs);
        const double tail123 = rms(r123.l, 2400, 4800);
        CHECK(tail123 > 0.01, "CC123 release tail died instantly (rms %.5f)", tail123);
        printf("ok  CC123 all-notes-off releases (tail rms %.5f)\n", tail123);
        rec_free(&r123);
        huk_dsp_free(&st123);

        HukState st7;
        HukParams p7;
        base_params(&p7);
        huk_dsp_init(&st7, fs, 2);
        huk_dsp_set_params(&st7, &p7);
        note_on(&st7, 69, 127);
        Rec r7 = render(&st7, 4800, fs);
        rec_free(&r7);
        HukEvent cc7zero = { HUK_EV_CONTROL, 7, 0, 0 };
        huk_dsp_event(&st7, &cc7zero);
        Rec r7z = render(&st7, 9600, fs);
        const double gated = rms(r7z.l, 4800, 9600);
        CHECK(gated < 0.002, "CC7=0 did not gate the synth (rms %.5f)", gated);
        HukEvent cc7full = { HUK_EV_CONTROL, 7, 127, 0 };
        huk_dsp_event(&st7, &cc7full);
        Rec r7f = render(&st7, 9600, fs);
        const double restored = rms(r7f.l, 4800, 9600);
        CHECK(restored > 0.05, "CC7=127 did not restore the synth (rms %.5f)", restored);
        printf("ok  CC7 volume gates synth (%.5f -> %.4f)\n", gated, restored);
        rec_free(&r7z);
        rec_free(&r7f);
        huk_dsp_free(&st7);
    }

    /* 15. arpeggiator: modes, octaves, gate, hold/latch, on/off transitions */
    {
        const int step = fs / 8; /* 120 BPM 1/16 = 0.125 s = 6000 samples */

        /* up: sorted ascending, first note plays immediately; the audio
         * pitch of the first step really is C4 */
        {
            HukState st;
            HukParams p;
            arp_params(&p, HUK_ARP_UP, 1, 0, 100);
            huk_dsp_init(&st, fs, 2);
            huk_dsp_set_params(&st, &p);
            note_on(&st, 67, 100);
            CHECK(st.arp_trig_note == 67 && st.arp_note == 67,
                  "arp first note did not play immediately (trig %d)", st.arp_trig_note);
            note_on(&st, 60, 100);
            note_on(&st, 64, 100);
            Rec r = render(&st, step, fs);
            /* before the first step boundary only the single first note
             * (67) is sounding */
            const double f0 = zc_freq(r.l, step / 6, step / 2, fs);
            CHECK(fabs(f0 - 392.0) < 12.0, "arp up first step %.1f Hz (want G4 392 from single held note)", f0);
            rec_free(&r);
            int seq[4];
            collect_steps(&st, fs, step, 4, seq);
            /* pattern sorted: 60,64,67 repeating; the render above already
             * consumed the first boundary, so collection starts at 67 */
            CHECK(seq[0] == 67 && seq[1] == 60 && seq[2] == 64 && seq[3] == 67,
                  "arp up sequence %d %d %d %d (want 67 60 64 67 rotation)", seq[0], seq[1], seq[2], seq[3]);
            printf("ok  arp up: sequence %d %d %d %d, freq %.1f Hz\n", seq[0], seq[1], seq[2], seq[3], f0);
            huk_dsp_free(&st);
        }

        /* down and up-down */
        {
            HukState st;
            HukParams p;
            arp_params(&p, HUK_ARP_DOWN, 1, 0, 100);
            huk_dsp_init(&st, fs, 2);
            huk_dsp_set_params(&st, &p);
            note_on(&st, 60, 100); note_on(&st, 64, 100); note_on(&st, 67, 100);
            int seq[8];
            collect_steps(&st, fs, step, 4, seq);
            CHECK(seq[0] == 64 && seq[1] == 60 && seq[2] == 67 && seq[3] == 64,
                  "arp down sequence %d %d %d %d (want 64 60 67 64)", seq[0], seq[1], seq[2], seq[3]);
            printf("ok  arp down: sequence %d %d %d %d\n", seq[0], seq[1], seq[2], seq[3]);
            huk_dsp_free(&st);

            HukState st2;
            arp_params(&p, HUK_ARP_UPDOWN, 1, 0, 100);
            huk_dsp_init(&st2, fs, 2);
            huk_dsp_set_params(&st2, &p);
            note_on(&st2, 60, 100); note_on(&st2, 64, 100); note_on(&st2, 67, 100);
            collect_steps(&st2, fs, step, 5, seq);
            CHECK(seq[0] == 64 && seq[1] == 67 && seq[2] == 64 && seq[3] == 60 && seq[4] == 64,
                  "arp up-down sequence %d %d %d %d %d (want 64 67 64 60 64, endpoints once)",
                  seq[0], seq[1], seq[2], seq[3], seq[4]);
            printf("ok  arp up-down: sequence %d %d %d %d %d\n", seq[0], seq[1], seq[2], seq[3], seq[4]);
            huk_dsp_free(&st2);
        }

        /* octaves expand the pattern; played keeps insertion order */
        {
            HukState st;
            HukParams p;
            arp_params(&p, HUK_ARP_UP, 2, 0, 100);
            huk_dsp_init(&st, fs, 2);
            huk_dsp_set_params(&st, &p);
            note_on(&st, 60, 100); note_on(&st, 64, 100);
            int seq[4];
            collect_steps(&st, fs, step, 4, seq);
            CHECK(seq[0] == 64 && seq[1] == 72 && seq[2] == 76 && seq[3] == 60,
                  "arp 2-octave up sequence %d %d %d %d (want 64 72 76 60)", seq[0], seq[1], seq[2], seq[3]);
            printf("ok  arp octaves: 2-octave up %d %d %d %d\n", seq[0], seq[1], seq[2], seq[3]);
            huk_dsp_free(&st);

            HukState st2;
            arp_params(&p, HUK_ARP_PLAYED, 1, 0, 100);
            huk_dsp_init(&st2, fs, 2);
            huk_dsp_set_params(&st2, &p);
            note_on(&st2, 67, 100); note_on(&st2, 60, 100); note_on(&st2, 64, 100);
            collect_steps(&st2, fs, step, 3, seq);
            CHECK(seq[0] == 60 && seq[1] == 64 && seq[2] == 67,
                  "arp played sequence %d %d %d (want 60 64 67 in press order)", seq[0], seq[1], seq[2]);
            printf("ok  arp played: press order kept (%d %d %d)\n", seq[0], seq[1], seq[2]);
            huk_dsp_free(&st2);
        }

        /* random: only held pitches, never the same pitch twice in a row */
        {
            HukState st;
            HukParams p;
            arp_params(&p, HUK_ARP_RANDOM, 1, 0, 100);
            huk_dsp_init(&st, fs, 2);
            huk_dsp_set_params(&st, &p);
            note_on(&st, 60, 100); note_on(&st, 64, 100); note_on(&st, 67, 100);
            int seq[24];
            collect_steps(&st, fs, step, 24, seq);
            int ok = 1;
            for (int i = 0; i < 24; ++i) {
                if (seq[i] != 60 && seq[i] != 64 && seq[i] != 67) ok = 0;
                if (i > 0 && seq[i] == seq[i - 1]) ok = 0;
            }
            CHECK(ok, "arp random left the held set or repeated a pitch");
            printf("ok  arp random: 24 steps stay in set, no repeats\n");
            huk_dsp_free(&st);
        }

        /* gate closes mid-step; releasing all keys (hold off) stops */
        {
            HukState st;
            HukParams p;
            arp_params(&p, HUK_ARP_UP, 1, 0, 50);
            huk_dsp_init(&st, fs, 2);
            huk_dsp_set_params(&st, &p);
            note_on(&st, 60, 100); note_on(&st, 64, 100);
            Rec r1 = render(&st, step / 2 - 500, fs);
            rec_free(&r1);
            CHECK(st.arp_sounding == 1 && st.arp_note == 60,
                  "arp gate closed early (sounding %d note %d)", st.arp_sounding, st.arp_note);
            Rec r2 = render(&st, 2000, fs); /* crosses the 50% gate point */
            rec_free(&r2);
            CHECK(st.arp_sounding == 0 && st.arp_note == -1,
                  "arp gate did not close at 50%% (sounding %d note %d)", st.arp_sounding, st.arp_note);
            printf("ok  arp gate: 50%% closes mid-step\n");
            note_off(&st, 60); note_off(&st, 64);
            CHECK(st.arp_running == 0 && st.arp_held_len == 0,
                  "arp kept running after all keys released (running %d held %d)",
                  st.arp_running, st.arp_held_len);
            Rec r3 = render(&st, fs / 2, fs);
            rec_free(&r3);
            CHECK(huk_dsp_active_voices(&st) == 0, "arp stop left voices (%d)", huk_dsp_active_voices(&st));
            printf("ok  arp stop: releasing keys stops and frees voices\n");
            huk_dsp_free(&st);
        }

        /* hold/latch: pattern survives release with the released chord;
         * a fresh note afterwards starts a new pattern */
        {
            HukState st;
            HukParams p;
            arp_params(&p, HUK_ARP_UP, 1, 1, 100);
            huk_dsp_init(&st, fs, 2);
            huk_dsp_set_params(&st, &p);
            note_on(&st, 60, 100); note_on(&st, 64, 100); note_on(&st, 67, 100);
            note_off(&st, 67); note_off(&st, 60); note_off(&st, 64);
            CHECK(st.arp_running == 1 && st.arp_latched == 1 && st.arp_held_len == 0,
                  "arp latch did not freeze (running %d latched %d held %d)",
                  st.arp_running, st.arp_latched, st.arp_held_len);
            int seq[3];
            collect_steps(&st, fs, step, 3, seq);
            int in_set = 1, seen60 = 0, seen67 = 0;
            for (int i = 0; i < 3; ++i) {
                if (seq[i] != 60 && seq[i] != 64 && seq[i] != 67) in_set = 0;
                if (seq[i] == 60) seen60 = 1;
                if (seq[i] == 67) seen67 = 1;
            }
            CHECK(in_set && seen60 && seen67,
                  "latched pattern lost the released chord (%d %d %d)", seq[0], seq[1], seq[2]);
            printf("ok  arp latch: frozen chord keeps stepping (%d %d %d)\n", seq[0], seq[1], seq[2]);
            note_on(&st, 69, 100);
            CHECK(st.arp_held_len == 1 && st.arp_trig_note == 69 && st.arp_latched == 0,
                  "fresh note after latch did not restart pattern (held %d trig %d latched %d)",
                  st.arp_held_len, st.arp_trig_note, st.arp_latched);
            printf("ok  arp latch: fresh note starts a new pattern\n");
            huk_dsp_free(&st);
        }

        /* enable over a held chord seeds the set; disable restores the chord */
        {
            HukState st;
            HukParams p;
            arp_params(&p, HUK_ARP_UP, 1, 0, 100);
            p.v[HUK_P_ARP_ON] = 0.0f;
            huk_dsp_init(&st, fs, 2);
            huk_dsp_set_params(&st, &p);
            note_on(&st, 60, 100); note_on(&st, 64, 100);
            Rec r = render(&st, 2048, fs);
            rec_free(&r);
            CHECK(huk_dsp_active_voices(&st) == 2, "chord before arp enable: %d voices", huk_dsp_active_voices(&st));
            p.v[HUK_P_ARP_ON] = 1.0f;
            huk_dsp_set_params(&st, &p);
            CHECK(st.arp_held_len == 2 && st.arp_running == 1 && st.arp_note == 60,
                  "arp enable did not seed from voices (held %d running %d note %d)",
                  st.arp_held_len, st.arp_running, st.arp_note);
            printf("ok  arp enable: seeds held set from sounding chord\n");
            p.v[HUK_P_ARP_ON] = 0.0f;
            huk_dsp_set_params(&st, &p);
            int have60 = 0, have64 = 0;
            for (int i = 0; i < HUK_MAX_VOICES; ++i) {
                if (!st.voice[i].active || st.voice[i].stage_amp == 4) continue;
                if (st.voice[i].note == 60) have60 = 1;
                if (st.voice[i].note == 64) have64 = 1;
            }
            CHECK(have60 && have64 && st.arp_held_len == 0,
                  "arp disable did not restore chord (60:%d 64:%d held %d)",
                  have60, have64, st.arp_held_len);
            printf("ok  arp disable: held chord restored as voices\n");
            huk_dsp_free(&st);
        }

        /* CC120 panic clears held notes; velocity-0 note-on is a note-off */
        {
            HukState st;
            HukParams p;
            arp_params(&p, HUK_ARP_UP, 1, 1, 100);
            huk_dsp_init(&st, fs, 2);
            huk_dsp_set_params(&st, &p);
            note_on(&st, 60, 100); note_on(&st, 64, 100);
            HukEvent run0 = { HUK_EV_NOTE_ON, 64, 0, 0 };
            huk_dsp_event(&st, &run0);
            CHECK(st.arp_held_len == 1, "vel-0 note-on did not release held note (held %d)", st.arp_held_len);
            HukEvent cc120 = { HUK_EV_CONTROL, 120, 0, 0 };
            huk_dsp_event(&st, &cc120);
            CHECK(st.arp_held_len == 0 && st.arp_running == 0,
                  "CC120 did not clear the arp (held %d running %d)", st.arp_held_len, st.arp_running);
            Rec r = render(&st, 2048, fs);
            rec_free(&r);
            CHECK(huk_dsp_active_voices(&st) == 0, "CC120 left arp voices (%d)", huk_dsp_active_voices(&st));
            printf("ok  arp: CC120 clears held, vel-0 acts as note-off\n");
            huk_dsp_free(&st);
        }

        /* built-in arp presets: count, find, apply, match */
        {
            CHECK(hurukey_arp_preset_count() >= 8, "arp preset count %d (want >= 8)", hurukey_arp_preset_count());
            const HukArpPreset *berlin = hurukey_arp_preset_find("berlin school");
            CHECK(berlin != NULL && berlin->mode == HUK_ARP_UPDOWN,
                  "arp preset find (case-insensitive) failed");
            HukParams p;
            hurukey_params_default(&p);
            const float cutoff_before = p.v[HUK_P_CUTOFF];
            hurukey_params_apply_arp_preset(&p, berlin);
            CHECK(p.v[HUK_P_ARP_ON] == 1.0f && p.v[HUK_P_ARP_MODE] == (float)HUK_ARP_UPDOWN &&
                  p.v[HUK_P_ARP_BPM] == 128.0f && p.v[HUK_P_ARP_GATE] == 60.0f &&
                  p.v[HUK_P_CUTOFF] == cutoff_before,
                  "arp preset apply wrong (on %.0f mode %.0f bpm %.0f gate %.0f)",
                  (double)p.v[HUK_P_ARP_ON], (double)p.v[HUK_P_ARP_MODE],
                  (double)p.v[HUK_P_ARP_BPM], (double)p.v[HUK_P_ARP_GATE]);
            CHECK(hurukey_params_match_arp_preset(&p) == 2,
                  "arp preset match %d (want Berlin index 2)", hurukey_params_match_arp_preset(&p));
            p.v[HUK_P_ARP_GATE] = 61.0f;
            CHECK(hurukey_params_match_arp_preset(&p) == -1, "tweaked preset still matched");
            printf("ok  arp presets: %d built in, apply+match verified\n", hurukey_arp_preset_count());
        }
    }

    if (failures) {
        fprintf(stderr, "%d/%d checks failed\n", failures, checks);
        return 1;
    }
    printf("all synth checks passed (%d)\n", checks);
    return 0;
}
