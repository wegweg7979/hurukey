/* hurukey_dsp.c - tiny polyphonic subtractive synth core. See hurukey_dsp.h. */
#include "hurukey_dsp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

enum { ENV_IDLE = 0, ENV_ATT = 1, ENV_DEC = 2, ENV_SUS = 3, ENV_REL = 4 };

static inline double ms_to_coef(float ms, int fs)
{
    double t = (double)ms * 0.001 * (double)fs;
    if (t < 1.0) t = 1.0;
    return 1.0 - exp(-1.0 / t);
}

/* Envelope segment coefficient: unlike ms_to_coef (a true time constant,
 * kept for the limiter release), an ADSR segment labelled N ms should be
 * essentially finished in N ms. This reaches 99.9% of the target gap in
 * the given time, matching the linear attack's "done in N ms" semantics. */
static inline double env_ms_to_coef(float ms, int fs)
{
    double t = (double)ms * 0.001 * (double)fs;
    if (t < 1.0) t = 1.0;
    return 1.0 - exp(-6.907755278982137 / t); /* ln(1000) */
}

static inline double hz_to_step(double hz, int fs)
{
    double dt = hz / (double)fs;
    if (dt < 0.0) dt = 0.0;
    if (dt > 0.45) dt = 0.45;
    return dt;
}

static inline double polyblep(double t, double dt)
{
    if (dt <= 0.0) return 0.0;
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0;
    }
    if (t > 1.0 - dt) {
        t = (t - 1.0) / dt;
        return t * t + t + t + 1.0;
    }
    return 0.0;
}

static inline float osc_sample(int wave, double ph, double dt)
{
    switch (wave) {
    case 0: /* sine */
        return (float)sin(2.0 * M_PI * ph);
    case 1: { /* square, polyBLEP */
        double s = (ph < 0.5) ? 1.0 : -1.0;
        s += polyblep(ph, dt);
        double p2 = ph + 0.5;
        if (p2 >= 1.0) p2 -= 1.0;
        s -= polyblep(p2, dt);
        return (float)s;
    }
    case 2: /* saw, polyBLEP */
        return (float)(2.0 * ph - 1.0 - polyblep(ph, dt));
    default: /* triangle */
        return (float)(1.0 - 4.0 * fabs(ph - 0.5));
    }
}

static void voice_reset_filter(HukVoice *v)
{
    v->ic1 = v->ic2 = 0.0f;
    v->ctl = 0;
}

void huk_dsp_init(HukState *s, int fs, int ch)
{
    if (!s) return;
    memset(s, 0, sizeof(*s));
    if (fs < 8000) fs = 48000;
    s->fs = fs;
    s->ch = ch ? ch : 2;
    hurukey_params_default(&s->prm);
    s->master_s = s->prm.v[HUK_P_MASTER];
    s->cutoff_s = s->prm.v[HUK_P_CUTOFF];
    /* bend_s/bend_tgt/sustain_ch are zeroed by the memset above */
    s->cc7_s = 1.0f;
    s->cc7_tgt = 1.0f;
    s->lfo_value = 0.0f;
    s->lim_gain = 1.0f;

    int w = (int)lround((double)HUK_LOOKAHEAD_MS * 0.001 * (double)fs);
    if (w < 8) w = 8;
    s->la_w = w;
    s->la_size = w; /* delay = window length: output at t is x[t-w], covered by the window */
    s->dq_cap = w + 4;
    s->dl_l = (float *)calloc((size_t)s->la_size, sizeof(float));
    s->dl_r = (float *)calloc((size_t)s->la_size, sizeof(float));
    s->dq_val = (float *)calloc((size_t)s->dq_cap, sizeof(float));
    s->dq_idx = (long *)calloc((size_t)s->dq_cap, sizeof(long));
    /* Reach 99.9% of the required gain reduction within the look-ahead
     * window, so a peak is fully turned down before the delayed sample it
     * threatens is emitted; the hard clamp below is then only a backstop
     * for overshoot beyond the window, not the limiter itself. */
    s->lim_att = (float)(1.0 - exp(-6.907755278982137 / (double)w));
    s->lim_rel = (float)ms_to_coef(HUK_LIMIT_RELEASE_MS, fs);
    s->inited = (s->dl_l && s->dl_r && s->dq_val && s->dq_idx) ? 1 : 0;
}

void huk_dsp_free(HukState *s)
{
    if (!s) return;
    free(s->dl_l); free(s->dl_r); free(s->dq_val); free(s->dq_idx);
    s->dl_l = s->dl_r = NULL;
    s->dq_val = NULL;
    s->dq_idx = NULL;
    s->inited = 0;
}

void huk_dsp_set_params(HukState *s, const HukParams *p)
{
    if (!s || !p) return;
    s->prm = *p;
    hurukey_params_clamp(&s->prm);
    if (!s->prm_valid) {
        /* First parameters: snap the smoothed globals instead of gliding from
         * the factory defaults. */
        s->master_s = s->prm.v[HUK_P_MASTER];
        s->cutoff_s = s->prm.v[HUK_P_CUTOFF];
        s->prm_valid = 1;
    }
}

static void voice_start(HukVoice *v, int note, int chan, uint32_t vel, unsigned long long age)
{
    /* Keep envelopes/filter state when stealing (starts at the current value,
     * so the old note fades instead of clicking). */
    if (!v->active) {
        v->amp_env = 0.0f;
        v->filt_env = 0.0f;
        v->stage_filt = ENV_IDLE;
        voice_reset_filter(v);
    }
    v->active = 1;
    v->note = note;
    v->chan = chan;
    v->ctl = 0; /* recompute filter coefficients on the first sample */
    v->vel = vel ? vel : 1u;
    v->age = age;
    v->sustained = 0;
    v->stage_amp = ENV_ATT;
    v->stage_filt = ENV_ATT;
    if (v->amp_env <= 0.0f) { v->ph1 = 0.0; v->ph2 = 0.0; }
}

static void voice_release(HukVoice *v)
{
    if (!v->active) return;
    if (v->stage_amp != ENV_REL && v->stage_amp != ENV_IDLE) v->stage_amp = ENV_REL;
    if (v->stage_filt != ENV_REL && v->stage_filt != ENV_IDLE) v->stage_filt = ENV_REL;
}

void huk_dsp_event(HukState *s, const HukEvent *e)
{
    if (!s || !e) return;
    const int chan = (e->ch > 15u) ? 15 : (int)e->ch;
    switch (e->type) {
    case HUK_EV_NOTE_ON: {
        const int note = (int)e->a & 127;
        uint32_t vel = e->b & 127u;
        if (vel == 0) { /* running status note-off */
            HukEvent off = { HUK_EV_NOTE_OFF, (uint32_t)note, 0, (uint32_t)chan };
            huk_dsp_event(s, &off);
            return;
        }
        /* Same note already sounding on this channel: retrigger it. */
        for (int i = 0; i < HUK_MAX_VOICES; ++i) {
            HukVoice *v = &s->voice[i];
            if (v->active && v->note == note && v->chan == chan && v->stage_amp != ENV_REL) {
                voice_start(v, note, chan, vel, ++s->note_counter);
                return;
            }
        }
        /* Free voice first; else steal the oldest, preferring released ones. */
        int pick = -1;
        for (int i = 0; i < HUK_MAX_VOICES; ++i) {
            if (!s->voice[i].active) { pick = i; break; }
        }
        if (pick < 0) {
            /* Prefer the oldest voice that is already releasing, else the oldest. */
            unsigned long long best_age = ~0ull;
            for (int i = 0; i < HUK_MAX_VOICES; ++i) {
                HukVoice *v = &s->voice[i];
                if (v->active && v->stage_amp == ENV_REL && v->age < best_age) {
                    best_age = v->age;
                    pick = i;
                }
            }
            if (pick < 0) {
                best_age = ~0ull;
                for (int i = 0; i < HUK_MAX_VOICES; ++i) {
                    HukVoice *v = &s->voice[i];
                    if (v->active && v->age < best_age) { best_age = v->age; pick = i; }
                }
            }
        }
        if (pick >= 0) voice_start(&s->voice[pick], note, chan, vel, ++s->note_counter);
        break;
    }
    case HUK_EV_NOTE_OFF: {
        const int note = (int)e->a & 127;
        for (int i = 0; i < HUK_MAX_VOICES; ++i) {
            HukVoice *v = &s->voice[i];
            if (!v->active || v->note != note || v->chan != chan) continue;
            if (s->sustain_ch[chan]) v->sustained = 1;
            else voice_release(v);
        }
        break;
    }
    case HUK_EV_PITCH_BEND: {
        long b = (long)e->a;
        if (b < 0) b = 0;
        if (b > 16383) b = 16383;
        /* Target in the range -2..+2 semitones for this channel; the
         * per-sample smoothing in huk_dsp_process glides bend_s to it. */
        s->bend_tgt[chan] = (float)(((double)b - 8192.0) / 8192.0 * 2.0);
        break;
    }
    case HUK_EV_CONTROL: {
        const int cc = (int)e->a & 127;
        const int val = (int)e->b & 127;
        if (cc == 7) {
            /* Channel volume: a global gain multiplier on top of the master
             * parameter (last channel to send CC7 wins). */
            s->cc7_tgt = (float)val / 127.0f;
        } else if (cc == 64) {
            const int on = val >= 64;
            if (s->sustain_ch[chan] && !on) {
                for (int i = 0; i < HUK_MAX_VOICES; ++i) {
                    HukVoice *v = &s->voice[i];
                    if (v->active && v->sustained && v->chan == chan) { v->sustained = 0; voice_release(v); }
                }
            }
            s->sustain_ch[chan] = on;
        } else if (cc == 120) {
            /* All sound off: silence this channel now, no release tail. */
            for (int i = 0; i < HUK_MAX_VOICES; ++i) {
                HukVoice *v = &s->voice[i];
                if (v->chan != chan) continue;
                v->active = 0;
                v->sustained = 0;
                v->stage_amp = ENV_IDLE;
                v->stage_filt = ENV_IDLE;
                v->amp_env = 0.0f;
                v->filt_env = 0.0f;
            }
            s->sustain_ch[chan] = 0;
        } else if (cc == 123) {
            /* All notes off is per-channel in MIDI; release this channel
             * through its envelope. */
            for (int i = 0; i < HUK_MAX_VOICES; ++i) {
                HukVoice *v = &s->voice[i];
                if (v->chan != chan) continue;
                v->sustained = 0;
                voice_release(v);
            }
            s->sustain_ch[chan] = 0;
        }
        break;
    }
    case HUK_EV_ALL_OFF:
        for (int i = 0; i < HUK_MAX_VOICES; ++i) voice_release(&s->voice[i]);
        memset(s->sustain_ch, 0, sizeof(s->sustain_ch));
        break;
    default:
        break;
    }
}

static inline float env_amp_step(HukState *s, HukVoice *v, float sus,
                                 float att_inc, float dec_c, float rel_c, float sus_c)
{
    if (!isfinite(v->amp_env)) { v->amp_env = 0.0f; v->stage_amp = ENV_ATT; }
    switch (v->stage_amp) {
    case ENV_ATT:
        v->amp_env += att_inc;
        if (v->amp_env >= 1.0f) { v->amp_env = 1.0f; v->stage_amp = ENV_DEC; }
        break;
    case ENV_DEC:
        v->amp_env += (sus - v->amp_env) * dec_c;
        if (fabsf(v->amp_env - sus) < 0.0005f) { v->amp_env = sus; v->stage_amp = ENV_SUS; }
        break;
    case ENV_SUS:
        /* Glide to the sustain level instead of snapping: the knob can be
         * moved while notes are held. sus_c is a fixed ~10 ms segment. */
        v->amp_env += (sus - v->amp_env) * sus_c;
        if (fabsf(v->amp_env - sus) < 0.0005f) v->amp_env = sus;
        break;
    case ENV_REL:
        v->amp_env += (0.0f - v->amp_env) * rel_c;
        if (v->amp_env < 0.0005f) { v->amp_env = 0.0f; v->stage_amp = ENV_IDLE; v->active = 0; }
        break;
    default:
        v->amp_env = 0.0f;
        break;
    }
    (void)s;
    return v->amp_env;
}

static inline float env_filt_step(HukVoice *v, float sus,
                                  float att_inc, float dec_c, float rel_c, float sus_c)
{
    if (!isfinite(v->filt_env)) { v->filt_env = 0.0f; v->stage_filt = ENV_ATT; }
    switch (v->stage_filt) {
    case ENV_ATT:
        v->filt_env += att_inc;
        if (v->filt_env >= 1.0f) { v->filt_env = 1.0f; v->stage_filt = ENV_DEC; }
        break;
    case ENV_DEC:
        v->filt_env += (sus - v->filt_env) * dec_c;
        if (fabsf(v->filt_env - sus) < 0.0005f) { v->filt_env = sus; v->stage_filt = ENV_SUS; }
        break;
    case ENV_SUS:
        v->filt_env += (sus - v->filt_env) * sus_c;
        if (fabsf(v->filt_env - sus) < 0.0005f) v->filt_env = sus;
        break;
    case ENV_REL:
        v->filt_env += (0.0f - v->filt_env) * rel_c;
        if (v->filt_env < 0.0005f) { v->filt_env = 0.0f; v->stage_filt = ENV_IDLE; }
        break;
    default:
        v->filt_env = 0.0f;
        break;
    }
    return v->filt_env;
}

void huk_dsp_process(HukState *s, float *buf, int frames)
{
    if (!s || !s->inited || !buf || frames <= 0) return;
    const int fs = s->fs;
    const float *P = s->prm.v;

    if (!s->prm_valid) {
        s->master_s = P[HUK_P_MASTER];
        s->cutoff_s = P[HUK_P_CUTOFF];
        s->prm_valid = 1;
    }

    /* A poisoned smoothed value (e.g. from a NaN written before clamping
     * learned to reject it) must not wedge the smoother forever. */
    if (!isfinite(s->master_s)) s->master_s = P[HUK_P_MASTER];
    if (!isfinite(s->cutoff_s)) s->cutoff_s = P[HUK_P_CUTOFF];

    /* Smooth continuous target edits with a fixed ~10 ms time constant (the
     * coefficient depends on the block length so it does not change with the
     * host's block size). */
    {
        double c = 1.0 - exp(-(double)frames / (0.010 * (double)fs));
        s->master_s += (P[HUK_P_MASTER] - s->master_s) * (float)c;
        s->cutoff_s += (P[HUK_P_CUTOFF] - s->cutoff_s) * (float)c;
        if (!isfinite(s->cc7_s)) s->cc7_s = 1.0f;
        if (!isfinite(s->cc7_tgt)) s->cc7_tgt = 1.0f;
        s->cc7_s += (s->cc7_tgt - s->cc7_s) * (float)c;
    }

    const float att_inc_amp = (float)(1.0 / ((double)P[HUK_P_AMP_ATT] * 0.001 * (double)fs));
    const float att_inc_filt = (float)(1.0 / ((double)P[HUK_P_FILT_ATT] * 0.001 * (double)fs));
    const float amp_dec_c = (float)env_ms_to_coef(P[HUK_P_AMP_DEC], fs);
    const float amp_rel_c = (float)env_ms_to_coef(P[HUK_P_AMP_REL], fs);
    const float filt_dec_c = (float)env_ms_to_coef(P[HUK_P_FILT_DEC], fs);
    const float filt_rel_c = (float)env_ms_to_coef(P[HUK_P_FILT_REL], fs);
    const float sus_c = (float)env_ms_to_coef(10.0f, fs);
    /* Pitch-bend glide: ~5 ms time constant, applied per sample below. */
    const float bend_c = (float)(1.0 - exp(-1.0 / (0.005 * (double)fs)));
    const float amp_sus = P[HUK_P_AMP_SUS];
    const float filt_sus = P[HUK_P_FILT_SUS];

    const int wave1 = (int)(P[HUK_P_OSC1_WAVE] + 0.5f);
    const int wave2 = (int)(P[HUK_P_OSC2_WAVE] + 0.5f);
    const float lev1 = P[HUK_P_OSC1_LEVEL];
    const float lev2 = P[HUK_P_OSC2_LEVEL];
    const float detune = P[HUK_P_OSC2_DETUNE];
    const int ftype = (int)(P[HUK_P_FILT_TYPE] + 0.5f);
    const float q = P[HUK_P_RESONANCE];
    const float filt_env_amt = P[HUK_P_FILT_ENV_AMT];
    const int lfo_wave = (int)(P[HUK_P_LFO_WAVE] + 0.5f);
    const double lfo_inc = (double)P[HUK_P_LFO_RATE] / (double)fs;
    const double lfo_pitch_semi = (double)P[HUK_P_LFO_PITCH] / 100.0;
    const double lfo_cut_oct = (double)P[HUK_P_LFO_CUTOFF];

    const float ceil_lin = (float)pow(10.0, (double)P[HUK_P_CEILING] / 20.0);
    const float lim_att = s->lim_att;
    const float lim_rel = s->lim_rel;
    const int la_w = s->la_w;
    const int la_size = s->la_size;
    const int dq_cap = s->dq_cap;
    float worst_gain = 1.0f;

    /* filter coefficient helper (TPT SVF) */
    const float kq = 1.0f / (q > 0.1f ? q : 0.1f);
    const double fc_max = (double)fs * 0.45;

    for (int i = 0; i < frames; ++i) {
        /* LFO */
        s->lfo_phase += lfo_inc;
        if (s->lfo_phase >= 1.0) s->lfo_phase -= floor(s->lfo_phase);
        const double lp = s->lfo_phase;
        float lfo;
        if (lfo_wave == 0) lfo = (float)sin(2.0 * M_PI * lp);
        else if (lfo_wave == 1) lfo = (float)(1.0 - 4.0 * fabs(lp - 0.5));
        else lfo = (lp < 0.5) ? 1.0f : -1.0f;
        s->lfo_value = lfo;

        for (int c = 0; c < 16; ++c)
            s->bend_s[c] += (s->bend_tgt[c] - s->bend_s[c]) * bend_c;

        float syn_l = 0.0f, syn_r = 0.0f;

        for (int vi = 0; vi < HUK_MAX_VOICES; ++vi) {
            HukVoice *v = &s->voice[vi];
            if (!v->active) continue;

            const float amp = env_amp_step(s, v, amp_sus, att_inc_amp, amp_dec_c, amp_rel_c, sus_c);
            const float fe = env_filt_step(v, filt_sus, att_inc_filt, filt_dec_c, filt_rel_c, sus_c);
            if (!v->active) continue;

            /* update filter coefficients at control rate (every 16 samples) */
            if (v->ctl == 0) {
                double fc = (double)s->cutoff_s *
                            pow(2.0, (double)fe * (double)filt_env_amt + (double)lfo * lfo_cut_oct);
                if (fc < 20.0) fc = 20.0;
                if (fc > fc_max) fc = fc_max;
                const double g = tan(M_PI * fc / (double)fs);
                v->g = (float)g;
                v->k = kq;
                v->a1 = (float)(1.0 / (1.0 + g * (g + kq)));
                v->a2 = (float)(g * v->a1);
                v->a3 = (float)(g * v->a2);
            }
            v->ctl = (v->ctl + 1) & 15;

            const double semi = (double)(v->note - 69) + (double)s->bend_s[v->chan] +
                                (double)lfo * lfo_pitch_semi;
            const double f1 = 440.0 * pow(2.0, semi / 12.0);
            const double f2 = 440.0 * pow(2.0, (semi + (double)detune) / 12.0);
            const double dt1 = hz_to_step(f1, fs);
            const double dt2 = hz_to_step(f2, fs);

            float s1 = osc_sample(wave1, v->ph1, dt1);
            float s2 = osc_sample(wave2, v->ph2, dt2);
            v->ph1 += dt1; if (v->ph1 >= 1.0) v->ph1 -= 1.0;
            v->ph2 += dt2; if (v->ph2 >= 1.0) v->ph2 -= 1.0;

            float x = (s1 * lev1 + s2 * lev2) * 0.5f;

            if (ftype != 3) {
                /* TPT state-variable filter */
                float v3 = x - v->ic2;
                float v1 = v->a1 * v->ic1 + v->a2 * v3;
                float v2 = v->ic2 + v->a2 * v->ic1 + v->a3 * v3;
                v->ic1 = 2.0f * v1 - v->ic1;
                v->ic2 = 2.0f * v2 - v->ic2;
                if (ftype == 0) x = v2;            /* low-pass */
                else if (ftype == 1) x = x - v->k * v1 - v2; /* high-pass */
                else x = v1;                        /* band-pass */
                if (!isfinite(x)) { x = 0.0f; v->ic1 = v->ic2 = 0.0f; }
            }

            /* Perceptual velocity curve (sqrt): linear amplitude makes the
             * bottom half of the keyboard nearly inaudible. */
            const float vel_gain = sqrtf((float)v->vel / 127.0f);
            const float out = x * amp * vel_gain;
            syn_l += out;
            syn_r += out;
        }

        const float synth_gain = s->master_s * s->cc7_s;
        float xl = buf[2 * i] + syn_l * synth_gain;
        float xr = buf[2 * i + 1] + syn_r * synth_gain;
        if (!isfinite(xl)) xl = 0.0f;
        if (!isfinite(xr)) xr = 0.0f;

        /* ---------- look-ahead limiter ---------- */
        const unsigned long long t = s->lim_t;
        const int slot = (int)(t % (unsigned long long)la_size);
        const float dl = s->dl_l[slot];
        const float dr = s->dl_r[slot];
        s->dl_l[slot] = xl;
        s->dl_r[slot] = xr;

        const float axl = fabsf(xl), axr = fabsf(xr);
        const float pk = axl > axr ? axl : axr;
        while (s->dq_len > 0) {
            const int back = (s->dq_head + s->dq_len - 1) % dq_cap;
            if (s->dq_val[back] <= pk) s->dq_len--;
            else break;
        }
        const int ins = (s->dq_head + s->dq_len) % dq_cap;
        s->dq_val[ins] = pk;
        s->dq_idx[ins] = (long)t;
        s->dq_len++;
        while (s->dq_len > 0 && s->dq_idx[s->dq_head] < (long)t - la_w) {
            s->dq_head = (s->dq_head + 1) % dq_cap;
            s->dq_len--;
        }
        const float wmax = s->dq_len > 0 ? s->dq_val[s->dq_head] : 0.0f;
        const float want = (wmax > ceil_lin) ? (ceil_lin / wmax) : 1.0f;
        if (want < s->lim_gain) s->lim_gain += (want - s->lim_gain) * lim_att;
        else s->lim_gain += (want - s->lim_gain) * lim_rel;
        if (s->lim_gain > 1.0f) s->lim_gain = 1.0f;
        const float g = s->lim_gain;
        if (g < worst_gain) worst_gain = g;

        float ol = dl * g, orr = dr * g;
        if (ol > ceil_lin) ol = ceil_lin; else if (ol < -ceil_lin) ol = -ceil_lin;
        if (orr > ceil_lin) orr = ceil_lin; else if (orr < -ceil_lin) orr = -ceil_lin;
        buf[2 * i] = ol;
        buf[2 * i + 1] = orr;
        s->lim_t = t + 1;
    }

    s->lim_gr_db = 20.0f * log10f(worst_gain > 1e-6f ? worst_gain : 1e-6f);
    s->lim_gr_db = s->lim_gr_db < 0.0f ? s->lim_gr_db : 0.0f;
    s->active_voices = 0;
    for (int i = 0; i < HUK_MAX_VOICES; ++i)
        if (s->voice[i].active) s->active_voices++;
}

int huk_dsp_active_voices(const HukState *s)
{
    return s ? s->active_voices : 0;
}
