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
    HukEvent e = { HUK_EV_NOTE_ON, (uint32_t)note, (uint32_t)vel };
    huk_dsp_event(st, &e);
}

static void note_off(HukState *st, int note)
{
    HukEvent e = { HUK_EV_NOTE_OFF, (uint32_t)note, 0 };
    huk_dsp_event(st, &e);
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
        HukEvent cc_on = { HUK_EV_CONTROL, 64, 127 };
        huk_dsp_event(&st, &cc_on);
        for (int n = 60; n < 92; ++n) note_off(&st, n);
        Rec r3 = render(&st, 4096, fs);
        rec_free(&r3);
        CHECK(huk_dsp_active_voices(&st) == 8, "sustain holds released notes (%d)", huk_dsp_active_voices(&st));
        HukEvent cc_off = { HUK_EV_CONTROL, 64, 0 };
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
        HukEvent off = { HUK_EV_ALL_OFF, 0, 0 };
        huk_dsp_event(&st, &off);
        for (int i = 0; i < 512; ++i) buf[i] = 0.0f;
        for (int k = 0; k < 320; ++k) { huk_dsp_process(&st, buf, 256); if (!all_finite(buf, 512)) break; }
        CHECK(all_finite(buf, 512), "output became non-finite after NaN input");
        printf("ok  NaN/Inf resistant\n");
        huk_dsp_free(&st);
    }

    if (failures) {
        fprintf(stderr, "%d/%d checks failed\n", failures, checks);
        return 1;
    }
    printf("all synth checks passed (%d)\n", checks);
    return 0;
}
