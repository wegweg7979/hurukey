/* Shared-file lifecycle + event ring checks for hurukey. */
#include <fcntl.h>
#include <glob.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/hurukey_shared.h"

#define CHECK(cond, ...) do { ++checks; if (!(cond)) { ++failures; \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

static int write_bytes(const char *path, const void *data, size_t n)
{
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    ssize_t w = write(fd, data, n);
    close(fd);
    return w == (ssize_t)n ? 0 : -1;
}

static long file_size(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

static int count_backups(const char *path)
{
    char pat[700];
    snprintf(pat, sizeof(pat), "%s.bak.*", path);
    glob_t g;
    int n = (glob(pat, 0, NULL, &g) == 0) ? (int)g.gl_pathc : 0;
    if (g.gl_pathc) globfree(&g);
    return n;
}

static void rm_lock(const char *path)
{
    char lock[600];
    snprintf(lock, sizeof(lock), "%s.lock", path);
    unlink(lock);
}

int main(void)
{
    int checks = 0, failures = 0;
    char dir[] = "/tmp/huk-life-XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    char p_missing[512], p_fresh[512], p_short[512], p_corrupt[512], p_ro[512], p_good[512], p_legacy[512];
    snprintf(p_missing, sizeof(p_missing), "%s/missing.shared", dir);
    snprintf(p_fresh,   sizeof(p_fresh),   "%s/fresh.shared", dir);
    snprintf(p_short,   sizeof(p_short),   "%s/short.shared", dir);
    snprintf(p_corrupt, sizeof(p_corrupt), "%s/corrupt.shared", dir);
    snprintf(p_ro,      sizeof(p_ro),      "%s/ro.shared", dir);
    snprintf(p_good,    sizeof(p_good),    "%s/good.shared", dir);
    snprintf(p_legacy,  sizeof(p_legacy),  "%s/legacy.shared", dir);

    /* 1. missing + create=0 */
    CHECK(hurukey_shared_open(p_missing, 0) == NULL, "create=0 on missing returned a mapping");
    CHECK(file_size(p_missing) < 0, "create=0 created the file");

    /* 2. fresh: defaults, params roundtrip, event ring order + overflow */
    HurukeyShared *sh = hurukey_shared_open(p_fresh, 1);
    CHECK(sh != NULL, "fresh create=1 returned NULL");
    if (sh) {
        CHECK(sh->magic == HUK_SHARED_MAGIC && sh->schema == HUK_SCHEMA, "fresh header wrong");
        CHECK(!hurukey_shared_initialised(sh), "fresh file must not be initialised");
        HukParams def, got;
        hurukey_params_default(&def);
        CHECK(sh->params.v[HUK_P_CUTOFF] == def.v[HUK_P_CUTOFF], "fresh params not defaults");
        HukParams in = def;
        in.v[HUK_P_CUTOFF] = 1234.0f;
        in.v[HUK_P_LFO_RATE] = 3.5f;
        in.v[HUK_P_CEILING] = -3.0f;
        hurukey_shared_write_params(sh, &in);
        CHECK(hurukey_shared_initialised(sh), "written params should read initialised");
        memset(&got, 0, sizeof(got));
        CHECK(hurukey_shared_read_params(sh, &got), "read params failed");
        CHECK(got.v[HUK_P_CUTOFF] == 1234.0f && got.v[HUK_P_LFO_RATE] == 3.5f
              && got.v[HUK_P_CEILING] == -3.0f, "params did not round-trip");

        for (int i = 0; i < 300; ++i) {
            HukEvent e = { HUK_EV_NOTE_ON, (uint32_t)(i & 127), 100, 0 };
            int ok = hurukey_shared_push_event(sh, &e);
            if (i < HUK_EVENT_RING) CHECK(ok == 1, "push %d dropped", i);
            else CHECK(ok == 0, "push %d accepted past the ring (%d)", i, ok);
        }
        int popped = 0;
        HukEvent ev;
        while (hurukey_shared_pop_event(sh, &ev)) {
            CHECK(ev.type == HUK_EV_NOTE_ON && ev.a == (uint32_t)(popped & 127) && ev.b == 100,
                  "event %d out of order (a=%u)", popped, ev.a);
            popped++;
        }
        CHECK(popped == HUK_EVENT_RING, "popped %d events, want %d", popped, HUK_EVENT_RING);
        /* ring works again after draining */
        HukEvent one = { HUK_EV_NOTE_OFF, 42, 0, 0 };
        CHECK(hurukey_shared_push_event(sh, &one) == 1, "push after drain failed");
        CHECK(hurukey_shared_pop_event(sh, &ev) && ev.type == HUK_EV_NOTE_OFF && ev.a == 42,
              "event after drain wrong");
        /* a lock wedged by a killed writer is stolen after a long spin */
        __atomic_store_n(&sh->ev_lock, 1u, __ATOMIC_RELEASE);
        HukEvent two = { HUK_EV_NOTE_ON, 43, 90, 0 };
        CHECK(hurukey_shared_push_event(sh, &two) == 1, "push did not recover a wedged lock");
        CHECK(__atomic_load_n(&sh->ev_lock, __ATOMIC_ACQUIRE) == 0, "lock left held after recovery");
        CHECK(hurukey_shared_pop_event(sh, &ev) && ev.a == 43 && ev.b == 90,
              "event after lock recovery wrong");
        hurukey_shared_close(sh);
    }

    /* 3. short file: create=0 refuses untouched, create=1 extends */
    {
        char hdr[128];
        memset(hdr, 0, sizeof(hdr));
        memcpy(hdr, &(uint32_t){HUK_SHARED_MAGIC}, 4);
        memcpy(hdr + offsetof(HurukeyShared, schema), &(uint32_t){HUK_SCHEMA}, 4);
        CHECK(write_bytes(p_short, hdr, sizeof(hdr)) == 0, "write short file");
        CHECK(hurukey_shared_open(p_short, 0) == NULL, "create=0 accepted a short file");
        CHECK(file_size(p_short) == (long)sizeof(hdr), "create=0 extended the short file");
        sh = hurukey_shared_open(p_short, 1);
        CHECK(sh != NULL, "create=1 rejected a short valid file");
        CHECK(file_size(p_short) >= (long)HUK_SHARED_SIZE, "short file not extended");
        if (sh) hurukey_shared_close(sh);
    }

    /* 4. corrupt + create=1: backup and reset */
    {
        char junk[4096];
        memset(junk, 0xAB, sizeof(junk));
        CHECK(write_bytes(p_corrupt, junk, sizeof(junk)) == 0, "write corrupt file");
        const int b0 = count_backups(p_corrupt);
        sh = hurukey_shared_open(p_corrupt, 1);
        CHECK(sh != NULL, "corrupt file not recovered");
        CHECK(count_backups(p_corrupt) == b0 + 1, "corrupt file not backed up");
        if (sh) {
            CHECK(sh->magic == HUK_SHARED_MAGIC && !hurukey_shared_initialised(sh), "recovered file wrong");
            hurukey_shared_close(sh);
        }
    }

    /* 5. corrupt + create=0: NULL, untouched, no backup */
    {
        char junk[4096];
        memset(junk, 0xCD, sizeof(junk));
        CHECK(write_bytes(p_ro, junk, sizeof(junk)) == 0, "write ro file");
        const int b0 = count_backups(p_ro);
        CHECK(hurukey_shared_open(p_ro, 0) == NULL, "create=0 accepted corrupt");
        char head[8];
        int rfd = open(p_ro, O_RDONLY);
        ssize_t got = rfd >= 0 ? read(rfd, head, sizeof(head)) : -1;
        if (rfd >= 0) close(rfd);
        CHECK(got == 8 && (unsigned char)head[0] == 0xCD && (unsigned char)head[7] == 0xCD,
              "create=0 modified corrupt content");
        CHECK(file_size(p_ro) == 4096, "create=0 changed corrupt file size");
        CHECK(count_backups(p_ro) == b0, "create=0 backed up corrupt file");
    }

    /* 6. compatible reopen keeps params */
    {
        HukParams in;
        hurukey_params_default(&in);
        in.v[HUK_P_MASTER] = 0.42f;
        sh = hurukey_shared_open(p_good, 1);
        CHECK(sh != NULL, "create good file failed");
        if (sh) { hurukey_shared_write_params(sh, &in); hurukey_shared_close(sh); }
        sh = hurukey_shared_open(p_good, 0);
        CHECK(sh != NULL, "reopen failed");
        if (sh) {
            HukParams out;
            CHECK(hurukey_shared_initialised(sh), "reopened not initialised");
            CHECK(hurukey_shared_read_params(sh, &out) && out.v[HUK_P_MASTER] == 0.42f
                  && out.v[HUK_P_OSC1_WAVE] == in.v[HUK_P_OSC1_WAVE], "params lost on reopen");
            hurukey_shared_close(sh);
        }
    }

    /* reserved legacy magic never migrates: corrupt path instead */
    {
        char buf[4096];
        memset(buf, 0, sizeof(buf));
        memcpy(buf, &(uint32_t){0x484B5930u}, 4); /* HKY0 */
        CHECK(write_bytes(p_legacy, buf, sizeof(buf)) == 0, "write legacy magic file");
        const int b0 = count_backups(p_legacy);
        sh = hurukey_shared_open(p_legacy, 1);
        CHECK(sh != NULL, "legacy-magic file not recovered");
        CHECK(count_backups(p_legacy) == b0 + 1, "legacy-magic file not reset/backed up");
        if (sh) { CHECK(sh->magic == HUK_SHARED_MAGIC, "legacy reset left wrong magic"); hurukey_shared_close(sh); }
    }

    /* 7. clamp rejects NaN/Inf; preset save/load round-trips and merges */
    {
        HukParams np;
        hurukey_params_default(&np);
        np.v[HUK_P_CUTOFF] = NAN;
        np.v[HUK_P_MASTER] = INFINITY;
        np.v[HUK_P_LFO_RATE] = -NAN;
        hurukey_params_clamp(&np);
        int all_finite = 1;
        for (int i = 0; i < HUK_PARAM_COUNT; ++i)
            if (!isfinite(np.v[i])) all_finite = 0;
        CHECK(all_finite, "clamp left a non-finite parameter");
        CHECK(np.v[HUK_P_CUTOFF] == 3500.0f, "NaN cutoff clamped to %.3f (want default)",
              (double)np.v[HUK_P_CUTOFF]);

        char preset[512];
        snprintf(preset, sizeof(preset), "%s/preset.txt", dir);
        HukParams in;
        hurukey_params_default(&in);
        in.v[HUK_P_CUTOFF] = 4321.0f;
        in.v[HUK_P_MASTER] = 0.42f;
        in.v[HUK_P_RESONANCE] = 3.25f;
        CHECK(hurukey_params_save_file(&in, preset) == 0, "preset save failed");
        HukParams out;
        hurukey_params_default(&out);
        out.v[HUK_P_CUTOFF] = 111.0f;
        const int n = hurukey_params_load_file(preset, &out);
        CHECK(n == HUK_PARAM_COUNT, "preset load applied %d keys (want %d)", n, HUK_PARAM_COUNT);
        CHECK(out.v[HUK_P_CUTOFF] == 4321.0f && out.v[HUK_P_MASTER] == 0.42f &&
              out.v[HUK_P_RESONANCE] == 3.25f, "preset values did not round-trip");

        const char *partial = "cutoff = 999\nmaster = 0.25\nbogus_key = 3\nresonance = nan\n";
        CHECK(write_bytes(preset, partial, strlen(partial)) == 0, "write partial preset");
        hurukey_params_default(&out);
        out.v[HUK_P_RESONANCE] = 7.5f;
        const int m = hurukey_params_load_file(preset, &out);
        CHECK(m == 2, "partial preset applied %d keys (want 2)", m);
        CHECK(out.v[HUK_P_CUTOFF] == 999.0f && out.v[HUK_P_MASTER] == 0.25f &&
              out.v[HUK_P_RESONANCE] == 7.5f, "partial preset merge wrong");
        CHECK(hurukey_params_load_file("/nonexistent-preset-xyz", &out) == -1,
              "missing preset did not return -1");

        /* arp params ride along in preset files with their stable keys */
        hurukey_params_default(&in);
        const HukArpPreset *berlin = hurukey_arp_preset_find("Berlin School");
        CHECK(berlin != NULL, "Berlin School arp preset not found");
        hurukey_params_apply_arp_preset(&in, berlin);
        CHECK(hurukey_params_save_file(&in, preset) == 0, "arp preset save failed");
        hurukey_params_default(&out);
        const int na = hurukey_params_load_file(preset, &out);
        CHECK(na == HUK_PARAM_COUNT, "arp preset load applied %d keys (want %d)", na, HUK_PARAM_COUNT);
        CHECK(out.v[HUK_P_ARP_ON] == 1.0f && out.v[HUK_P_ARP_MODE] == (float)HUK_ARP_UPDOWN &&
              out.v[HUK_P_ARP_BPM] == 128.0f && out.v[HUK_P_ARP_GATE] == 60.0f &&
              out.v[HUK_P_ARP_OCTAVES] == 2.0f,
              "arp preset values did not round-trip (on %.0f mode %.0f bpm %.0f gate %.0f oct %.0f)",
              (double)out.v[HUK_P_ARP_ON], (double)out.v[HUK_P_ARP_MODE],
              (double)out.v[HUK_P_ARP_BPM], (double)out.v[HUK_P_ARP_GATE],
              (double)out.v[HUK_P_ARP_OCTAVES]);
        CHECK(hurukey_params_match_arp_preset(&out) == 2, "loaded arp preset does not match Berlin");
        unlink(preset);
    }

    const char *all[] = { p_missing, p_fresh, p_short, p_corrupt, p_ro, p_good, p_legacy };
    for (size_t i = 0; i < 7; ++i) { unlink(all[i]); rm_lock(all[i]); }
    char pat[600];
    snprintf(pat, sizeof(pat), "%s/*.bak.*", dir);
    glob_t g;
    if (glob(pat, 0, NULL, &g) == 0) {
        for (size_t i = 0; i < g.gl_pathc; ++i) unlink(g.gl_pathv[i]);
        globfree(&g);
    }
    rmdir(dir);

    if (failures) { fprintf(stderr, "%d/%d checks failed\n", failures, checks); return 1; }
    printf("PASS shared-file lifecycle + event ring (%d checks)\n", checks);
    return 0;
}
