/* hurukey_cli.c - hurukey's command line front end.
 *
 *   hurukey --emit-conf [--plugin PATH] [--target NAME]
 *   hurukey --defaults          print the factory parameter values
 *   hurukey --live [--set KEY=VALUE ...]   read/write the shared live params
 *                                          (--set merges into current values)
 *   hurukey --save-preset [FILE]           shared params -> preset file
 *   hurukey --load-preset [FILE]           preset file -> shared params
 *   hurukey --arp-presets                  list the built-in arpeggiator presets
 *   hurukey --arp-preset NAME              apply an arp preset to the live params
 *   hurukey --push-note N | --push-all-off queue a MIDI event into the shared ring
 *   hurukey --note N [--secs S] [--set ..] render one note to stdout (f32le)
 */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hurukey_dsp.h"
#include "hurukey_shared.h"

#ifndef HURUKEY_VERSION
#define HURUKEY_VERSION "0.1.0"
#endif

static void usage(FILE *out)
{
    fprintf(out,
        "Usage: hurukey [options]\n"
        "  --emit-conf [--plugin PATH] [--target NAME] [--input NAME|system]\n"
        "                                PipeWire filter-chain block (input taps a source)\n"
        "  --defaults                                    print the factory parameters\n"
        "  --live [--set KEY=VALUE ...]                  read/write the shared live params\n"
        "  --save-preset [FILE]                          shared params to preset file\n"
        "  --load-preset [FILE]                          preset file to shared params\n"
        "  --arp-presets                                 list built-in arpeggiator presets\n"
        "  --arp-preset NAME                             apply an arp preset live (arp on)\n"
        "  --push-note N | --push-all-off                queue a MIDI event into the shared ring\n"
        "  --note N [--secs S] [--set KEY=VALUE ...]     render one note to stdout (f32le)\n"
        "  --version\n");
}

/* Strict number parsing: the whole token must be consumed and the result
 * finite. (atof silently mapped "abc" to 0 and accepted "nan".) */
static int parse_double(const char *s, double *out)
{
    if (!s || !*s) return 0;
    char *end = NULL;
    errno = 0;
    const double v = strtod(s, &end);
    if (end == s || *end != '\0' || errno == ERANGE || !isfinite(v)) return 0;
    *out = v;
    return 1;
}

static int parse_long(const char *s, long *out)
{
    if (!s || !*s) return 0;
    char *end = NULL;
    errno = 0;
    const long v = strtol(s, &end, 10);
    if (end == s || *end != '\0' || errno == ERANGE) return 0;
    *out = v;
    return 1;
}

/* Write s as a quoted SPA/PipeWire string, escaping quotes and backslashes
 * so a plugin path or sink name can never break out of the string. Only the
 * first n bytes are written: a sink-monitor name is shortened by dropping its
 * ".monitor" suffix and must stay escaped while it is. */
static void fprint_quoted_n(FILE *out, const char *s, size_t n)
{
    fputc('"', out);
    for (const char *p = s; n-- > 0 && *p; ++p) {
        if (*p == '"' || *p == '\\') fputc('\\', out);
        fputc(*p, out);
    }
    fputc('"', out);
}

static void fprint_quoted(FILE *out, const char *s)
{
    fprint_quoted_n(out, s, strlen(s));
}

/* A Pulse sink-monitor source name ("<sink>.monitor"). */
static int ends_with_monitor(const char *s)
{
    const size_t n = s ? strlen(s) : 0;
    return n > 8 && strcmp(s + n - 8, ".monitor") == 0;
}


/* Requested node latency in frames: $HURUKEY_LATENCY, default 256 (~5.3 ms
 * at 48 kHz instead of PipeWire's 1024-frame default quantum); 0 disables
 * the request (no node.latency emitted). */
static int latency_frames(const char *envname)
{
    const char *e = getenv(envname);
    if (e && *e) {
        char *end = NULL;
        long v = strtol(e, &end, 10);
        if (end && !*end) {
            if (v == 0) return 0;
            if (v >= 32 && v <= 8192) return (int)v;
        }
    }
    return 256;
}

static void emit_conf(FILE *out, const char *plugin, const char *target, const char *input)
{
    static char default_plugin[1024];
    const char *pl = plugin && *plugin ? plugin : "";
    const int lat = latency_frames("HURUKEY_LATENCY");
    const int source_mode = input && *input && strcmp(input, "system") != 0;
    /* A sink monitor is a Pulse-layer name: the native graph has no
     * "<sink>.monitor" node to point at (pipewire-pulse synthesizes the
     * source). WirePlumber links a capture node to a sink's monitor ports
     * only when the stream asks for the sink (stream.capture.sink) and the
     * target is the sink itself, so the suffix comes off and the flag goes
     * on — the same config then works with or without the Pulse layer. */
    const int monitor_tap = source_mode && ends_with_monitor(input);
    if (!*pl) {
        /* The Makefile's default install keeps the .so here; ctl passes an
         * explicit --plugin, this default is for a bare --emit-conf. */
        const char *home = getenv("HOME");
        if (home && *home &&
            snprintf(default_plugin, sizeof(default_plugin),
                     "%s/.local/lib/ladspa/hurukey.so", home) < (int)sizeof(default_plugin))
            pl = default_plugin;
    }
    fprintf(out, "# hurukey - PipeWire filter chain (synth, standalone sink)\n");
    if (lat > 0) fprintf(out, "# node latency request: %d/48000 frames (~%.1f ms; $HURUKEY_LATENCY)\n", lat, lat * 1000.0 / 48000);
    if (source_mode) { fprintf(out, "# input: source "); fprint_quoted(out, input);
        fprintf(out, monitor_tap ? " (native sink tap; no virtual sink)\n" : " (capture target; no virtual sink)\n"); }
    fprintf(out, "# generated by hurukey --emit-conf\n\n");
    fprintf(out, "context.modules = [\n");
    fprintf(out, "    {   name = libpipewire-module-filter-chain\n");
    fprintf(out, "        flags = [ nofail ]\n");
    fprintf(out, "        args = {\n");
    fprintf(out, "            node.description = \"huruKey synth\"\n");
    fprintf(out, "            media.name       = \"huruKey synth\"\n");
    fprintf(out, "            filter.graph = {\n");
    fprintf(out, "                nodes = [\n");
    fprintf(out, "                    {\n");
    fprintf(out, "                        type   = ladspa\n");
    fprintf(out, "                        name   = syn\n");
    fprintf(out, "                        plugin = ");
    fprint_quoted(out, pl);
    fprintf(out, "\n");
    fprintf(out, "                        label  = hurukey_synth\n");
    fprintf(out, "                        control = {\n");
    fprintf(out, "                            0 = 0\n");
    fprintf(out, "                        }\n");
    fprintf(out, "                    }\n");
    fprintf(out, "                ]\n");
    fprintf(out, "                inputs  = [ \"syn:Input L\" \"syn:Input R\" ]\n");
    fprintf(out, "                outputs = [ \"syn:Output L\" \"syn:Output R\" ]\n");
    fprintf(out, "            }\n");
    /* Not passive: a synth has to keep processing while nothing feeds the sink,
     * otherwise MIDI notes only sound while some app is playing into it. */
    fprintf(out, "            capture.props = {\n");
    if (source_mode) {
        fprintf(out, "                node.name        = \"hurukey.capture\"\n");
        fprintf(out, "                node.description = \"huruKey synth\"\n");
        fprintf(out, "                audio.channels   = 2\n");
        fprintf(out, "                audio.position   = [ FL FR ]\n");
        if (lat > 0) fprintf(out, "                node.latency     = \"%d/48000\"\n", lat);
        if (monitor_tap) fprintf(out, "                stream.capture.sink = true\n");
        fprintf(out, "                target.object    = ");
        /* A monitor tap targets the sink itself: its monitor ports are what
         * WirePlumber connects when stream.capture.sink is set. */
        if (monitor_tap) fprint_quoted_n(out, input, strlen(input) - 8);
        else fprint_quoted(out, input);
        fprintf(out, "\n");
    } else {
        fprintf(out, "                node.name        = \"hurukey.sink\"\n");
        fprintf(out, "                node.description = \"huruKey synth\"\n");
        fprintf(out, "                media.class      = \"Audio/Sink\"\n");
        fprintf(out, "                audio.channels   = 2\n");
        fprintf(out, "                audio.position   = [ FL FR ]\n");
        if (lat > 0) fprintf(out, "                node.latency     = \"%d/48000\"\n", lat);
    }
    fprintf(out, "            }\n");
    fprintf(out, "            playback.props = {\n");
    fprintf(out, "                node.name    = \"hurukey.playback\"\n");
    if (lat > 0) fprintf(out, "                node.latency = \"%d/48000\"\n", lat);
    if (target && *target) {
        fprintf(out, "                node.target  = ");
        fprint_quoted(out, target);
        fprintf(out, "\n");
    }
    fprintf(out, "            }\n");
    fprintf(out, "        }\n");
    fprintf(out, "    }\n");
    fprintf(out, "]\n");
}

static void print_params(const HukParams *p)
{
    for (int k = 0; k < HUK_PARAM_COUNT; ++k)
        printf("%s = %g\n", hurukey_param_key(k), (double)p->v[k]);
}

static int resolve_preset_path(const char *explicit_path, char *buf, size_t n)
{
    if (explicit_path && *explicit_path)
        return snprintf(buf, n, "%s", explicit_path) < (int)n ? 0 : -1;
    return hurukey_preset_default_path(buf, n);
}

int main(int argc, char **argv)
{
    const char *emit_plugin = NULL, *emit_target = NULL, *emit_input = NULL;
    const char *preset_path = NULL;
    const char *arp_preset_name = NULL;
    int do_conf = 0, do_defaults = 0, do_live = 0, do_version = 0, do_arp_list = 0;
    int do_preset_save = 0, do_preset_load = 0;
    int do_push_note = 0, do_push_all_off = 0;
    int have_note = 0;
    long note = -1;
    double secs = 1.0;
    HukParams live = { {0} };
    hurukey_params_default(&live);
    int live_mask[HUK_PARAM_COUNT] = {0};
    int live_set = 0;

    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        const char *v = (i + 1 < argc) ? argv[i + 1] : NULL;
        if ((!strcmp(a, "--plugin") || !strcmp(a, "--target") || !strcmp(a, "--input") ||
             !strcmp(a, "--note") || !strcmp(a, "--secs") || !strcmp(a, "--set") ||
             !strcmp(a, "--push-note") || !strcmp(a, "--arp-preset")) && !v) {
            fprintf(stderr, "hurukey: %s needs a value\n", a);
            return 2;
        }
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(stdout); return 0; }
        else if (!strcmp(a, "--version")) do_version = 1;
        else if (!strcmp(a, "--emit-conf")) do_conf = 1;
        else if (!strcmp(a, "--plugin")) emit_plugin = argv[++i];
        else if (!strcmp(a, "--target")) emit_target = argv[++i];
        else if (!strcmp(a, "--input")) emit_input = argv[++i];
        else if (!strcmp(a, "--defaults")) do_defaults = 1;
        else if (!strcmp(a, "--live")) do_live = 1;
        else if (!strcmp(a, "--save-preset")) {
            do_preset_save = 1;
            if (v && strncmp(v, "--", 2) != 0) preset_path = argv[++i];
        }
        else if (!strcmp(a, "--load-preset")) {
            do_preset_load = 1;
            if (v && strncmp(v, "--", 2) != 0) preset_path = argv[++i];
        }
        else if (!strcmp(a, "--arp-presets")) do_arp_list = 1;
        else if (!strcmp(a, "--arp-preset")) arp_preset_name = argv[++i];
        else if (!strcmp(a, "--push-note")) {
            if (!parse_long(argv[++i], &note) || note < 0 || note > 127) {
                fprintf(stderr, "hurukey: --push-note needs a MIDI note number 0..127\n");
                return 2;
            }
            do_push_note = 1;
        } else if (!strcmp(a, "--push-all-off")) do_push_all_off = 1;
        else if (!strcmp(a, "--note")) {
            if (!parse_long(argv[++i], &note) || note < 0 || note > 127) {
                fprintf(stderr, "hurukey: --note needs a MIDI note number 0..127\n");
                return 2;
            }
            have_note = 1;
        }
        else if (!strcmp(a, "--secs")) {
            if (!parse_double(argv[++i], &secs) || secs < 0.0) {
                fprintf(stderr, "hurukey: --secs needs a non-negative number\n");
                return 2;
            }
        }
        else if (!strcmp(a, "--raw")) { /* accepted for compatibility; output is always raw f32le */ }
        else if (!strcmp(a, "--set")) {
            const char *kv = argv[++i];
            const char *eq = strchr(kv, '=');
            if (!eq) { fprintf(stderr, "hurukey: --set needs KEY=VALUE\n"); return 2; }
            const size_t kl = (size_t)(eq - kv);
            int found = -1;
            for (int k = 0; k < HUK_PARAM_COUNT; ++k) {
                const char *name = hurukey_param_key(k);
                if (strlen(name) == kl && !strncmp(name, kv, kl)) found = k;
            }
            if (found < 0) { fprintf(stderr, "hurukey: no parameter '%.*s'\n", (int)kl, kv); return 2; }
            double value = 0.0;
            if (!parse_double(eq + 1, &value)) {
                fprintf(stderr, "hurukey: --set %s needs a numeric value\n", hurukey_param_key(found));
                return 2;
            }
            live.v[found] = (float)value;
            live_mask[found] = 1;
            live_set = 1;
        } else { fprintf(stderr, "hurukey: unknown argument %s\n", a); return 2; }
    }

    if (do_version) { printf("hurukey %s\n", HURUKEY_VERSION); return 0; }
    if (do_defaults) {
        HukParams p;
        hurukey_params_default(&p);
        print_params(&p);
        return 0;
    }
    if (do_conf) { emit_conf(stdout, emit_plugin, emit_target, emit_input); return 0; }
    if (do_arp_list) {
        static const char *const modes[HUK_ARP_MODE_COUNT] = {
            "up", "down", "up-down", "down-up", "random", "played"
        };
        static const char *const divs[HUK_ARP_DIV_COUNT] = {
            "1/4", "1/8", "1/8.", "1/8T", "1/16", "1/16T", "1/32"
        };
        for (int i = 0; i < hurukey_arp_preset_count(); ++i) {
            const HukArpPreset *pr = hurukey_arp_preset_at(i);
            printf("%s: mode=%s div=%s bpm=%g gate=%g octaves=%d hold=%d\n",
                   pr->name, modes[pr->mode], divs[pr->div], (double)pr->bpm,
                   (double)pr->gate, pr->octaves, pr->hold);
        }
        return 0;
    }
    if (arp_preset_name) {
        const HukArpPreset *pr = hurukey_arp_preset_find(arp_preset_name);
        if (!pr) {
            fprintf(stderr, "hurukey: unknown arp preset '%s' (see --arp-presets)\n",
                    arp_preset_name);
            return 2;
        }
        char path[512];
        if (hurukey_shared_default_path(path, sizeof(path)) != 0) {
            fprintf(stderr, "hurukey: no XDG_RUNTIME_DIR (or HURUKEY_SHARED) for the shared file\n");
            return 1;
        }
        HurukeyShared *sh = hurukey_shared_open(path, 1);
        if (!sh) { fprintf(stderr, "hurukey: could not open %s\n", path); return 1; }
        HukParams cur;
        hurukey_params_default(&cur);
        if (hurukey_shared_initialised(sh)) {
            HukParams read;
            if (hurukey_shared_read_params(sh, &read)) cur = read;
        }
        hurukey_params_apply_arp_preset(&cur, pr);
        hurukey_shared_write_params(sh, &cur);
        hurukey_shared_close(sh);
        printf("arp preset: %s\n", pr->name);
        return 0;
    }
    if (do_preset_save || do_preset_load) {
        if (do_preset_save && do_preset_load) {
            fprintf(stderr, "hurukey: --save-preset and --load-preset are mutually exclusive\n");
            return 2;
        }
        char path[512];
        if (resolve_preset_path(preset_path, path, sizeof(path)) != 0) {
            fprintf(stderr, "hurukey: no preset path (set HOME, XDG_CONFIG_HOME or HURUKEY_PRESET)\n");
            return 1;
        }
        char shared_path[512];
        if (hurukey_shared_default_path(shared_path, sizeof(shared_path)) != 0) {
            fprintf(stderr, "hurukey: no XDG_RUNTIME_DIR (or HURUKEY_SHARED) for the shared file\n");
            return 1;
        }
        HurukeyShared *sh = hurukey_shared_open(shared_path, 1);
        if (!sh) { fprintf(stderr, "hurukey: could not open %s\n", shared_path); return 1; }
        HukParams cur;
        hurukey_params_default(&cur);
        if (hurukey_shared_initialised(sh)) {
            HukParams read;
            if (hurukey_shared_read_params(sh, &read)) cur = read;
        }
        if (do_preset_save) {
            if (hurukey_params_save_file(&cur, path) != 0) {
                fprintf(stderr, "hurukey: could not write preset %s\n", path);
                hurukey_shared_close(sh);
                return 1;
            }
            printf("preset: wrote %s\n", path);
        } else {
            const int n = hurukey_params_load_file(path, &cur);
            if (n < 0) {
                fprintf(stderr, "hurukey: could not read preset %s\n", path);
                hurukey_shared_close(sh);
                return 1;
            }
            hurukey_shared_write_params(sh, &cur);
            printf("preset: loaded %d keys from %s\n", n, path);
        }
        hurukey_shared_close(sh);
        return 0;
    }
    if (do_live) {
        char path[512];
        if (hurukey_shared_default_path(path, sizeof(path)) != 0) {
            fprintf(stderr, "hurukey: no XDG_RUNTIME_DIR (or HURUKEY_SHARED) for the shared file\n");
            return 1;
        }
        HurukeyShared *sh = hurukey_shared_open(path, 1);
        if (!sh) { fprintf(stderr, "hurukey: could not open %s\n", path); return 1; }
        if (live_set) {
            /* Merge the --set keys into the *current* live values. Writing
             * the defaults-based struct here used to reset every other
             * parameter to factory values on each tweak. */
            HukParams base;
            hurukey_params_default(&base);
            if (hurukey_shared_initialised(sh)) {
                HukParams cur;
                if (hurukey_shared_read_params(sh, &cur)) base = cur;
            }
            for (int k = 0; k < HUK_PARAM_COUNT; ++k)
                if (live_mask[k]) base.v[k] = live.v[k];
            hurukey_shared_write_params(sh, &base);
            printf("live: wrote parameters to %s\n", path);
        } else {
            HukParams cur;
            if (hurukey_shared_initialised(sh) && hurukey_shared_read_params(sh, &cur)) {
                print_params(&cur);
            } else {
                print_params(&live);
            }
        }
        hurukey_shared_close(sh);
        return 0;
    }
    /* Live MIDI injection: queue into the shared ring the plugin drains at the
     * start of every audio chunk. This is how a scripted or private-host run
     * drives the synth without an ALSA sequencer (--note renders offline). */
    if (do_push_note || do_push_all_off) {
        char path[512];
        if (hurukey_shared_default_path(path, sizeof(path)) != 0) {
            fprintf(stderr, "hurukey: no XDG_RUNTIME_DIR (or HURUKEY_SHARED) for the shared file\n");
            return 1;
        }
        HurukeyShared *sh = hurukey_shared_open(path, 1);
        if (!sh) { fprintf(stderr, "hurukey: could not open %s\n", path); return 1; }
        HukEvent e;
        if (do_push_all_off) {
            e.type = HUK_EV_ALL_OFF;
            e.a = e.b = 0;
            e.ch = 0;
        } else {
            e.type = HUK_EV_NOTE_ON;
            e.a = (uint32_t)note;
            e.b = 100;
            e.ch = 0;
        }
        if (hurukey_shared_push_event(sh, &e) == 0) {
            fprintf(stderr, "hurukey: event ring full or busy (%s)\n", path);
            hurukey_shared_close(sh);
            return 1;
        }
        printf("queued %s to %s\n", do_push_all_off ? "all-off" : "note", path);
        hurukey_shared_close(sh);
        return 0;
    }
    if (have_note) {
        const int fs = 48000;
        HukState st;
        huk_dsp_init(&st, fs, 2);
        HukParams p;
        hurukey_params_default(&p);
        for (int k = 0; k < HUK_PARAM_COUNT; ++k)
            if (live_mask[k]) p.v[k] = live.v[k];
        huk_dsp_set_params(&st, &p);
        HukEvent on = { HUK_EV_NOTE_ON, (uint32_t)note, 100, 0 };
        huk_dsp_event(&st, &on);
        const long long total = llround(secs * (double)fs);
        float *buf = (float *)calloc(1024 * 2, sizeof(float));
        if (!buf) {
            fprintf(stderr, "hurukey: out of memory\n");
            huk_dsp_free(&st);
            return 1;
        }
        long long done = 0;
        while (done < total) {
            long long left = total - done;
            const int n = left > 1024 ? 1024 : (int)left;
            memset(buf, 0, (size_t)n * 2 * sizeof(float));
            huk_dsp_process(&st, buf, n);
            if (fwrite(buf, sizeof(float), (size_t)n * 2, stdout) < (size_t)n * 2) {
                fprintf(stderr, "hurukey: writing rendered audio failed\n");
                free(buf);
                huk_dsp_free(&st);
                return 1;
            }
            done += n;
        }
        free(buf);
        huk_dsp_free(&st);
        return 0;
    }
    usage(stderr);
    return 2;
}
