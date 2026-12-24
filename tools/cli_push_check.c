/* tools/cli_push_check.c - the CLI's live MIDI injection, end to end.
 *
 *   tools/cli_push_check [PATH-TO-hurukey]
 *
 * `hurukey --push-note N` / `--push-all-off` are how a private-host or
 * scripted run drives the synth without an ALSA sequencer: they queue into
 * the same shared-file ring the plugin drains at the start of every audio
 * chunk. This check runs the real binary against a throwaway $HURUKEY_SHARED
 * and pops the ring through the shared API, so the flag, the shared path
 * resolution and the event encoding are all exercised together.
 * Hermetic: nothing here opens the session's shared file or a sound device.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../src/hurukey_shared.h"

static int checks = 0, failures = 0;
#define CHECK(cond, ...) do { ++checks; if (!(cond)) { ++failures; \
    fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

/* Run the CLI with the scratch shared file in its environment. */
static int run_cli(const char *bin, const char *shared, const char *arg, int value)
{
    char cmd[1024];
    if (value >= 0)
        snprintf(cmd, sizeof(cmd), "HURUKEY_SHARED='%s' '%s' %s %d >/dev/null 2>&1",
                 shared, bin, arg, value);
    else
        snprintf(cmd, sizeof(cmd), "HURUKEY_SHARED='%s' '%s' %s >/dev/null 2>&1",
                 shared, bin, arg);
    const int st = system(cmd);
    if (st == -1) return -1;
    if (!WIFEXITED(st)) return -1;
    return WEXITSTATUS(st);
}

int main(int argc, char **argv)
{
    const char *bin = (argc > 1) ? argv[1] : "./hurukey";

    char tmp[] = "/tmp/huk-push-XXXXXX";
    if (!mkdtemp(tmp)) { perror("mkdtemp"); return 1; }
    char shared[512], lock[600];
    snprintf(shared, sizeof(shared), "%s/hurukey.shared", tmp);
    snprintf(lock, sizeof(lock), "%s.lock", shared);
    setenv("HURUKEY_SHARED", shared, 1);

    /* Before anything is pushed the ring must be empty: a "pass" here cannot
     * come from a stale file, because the file is ours and new. */
    HurukeyShared *sh = hurukey_shared_open(shared, 1);
    CHECK(sh != NULL, "could not open the scratch shared file %s", shared);
    if (!sh) return 1;
    HukEvent ev;
    CHECK(hurukey_shared_pop_event(sh, &ev) == 0, "the fresh ring is not empty");
    hurukey_shared_close(sh);

    /* 1. --push-note 64 queues exactly one note-on carrying that note. */
    CHECK(run_cli(bin, shared, "--push-note", 64) == 0,
          "--push-note 64 did not exit 0 (%s)", bin);
    sh = hurukey_shared_open(shared, 0);
    CHECK(sh != NULL, "could not reopen %s", shared);
    if (!sh) return 1;
    memset(&ev, 0, sizeof(ev));
    const int got = hurukey_shared_pop_event(sh, &ev);
    CHECK(got != 0, "the ring holds no event after --push-note 64");
    CHECK(ev.type == HUK_EV_NOTE_ON, "queued event type %u (want NOTE_ON %d)",
          (unsigned)ev.type, (int)HUK_EV_NOTE_ON);
    CHECK(ev.a == 64u, "queued note %u (want 64)", (unsigned)ev.a);
    const unsigned queued_note = ev.a, queued_vel = ev.b;
    CHECK(ev.b > 0u, "queued velocity %u (want > 0)", (unsigned)ev.b);
    CHECK(hurukey_shared_pop_event(sh, &ev) == 0, "exactly one event must be queued per call");
    hurukey_shared_close(sh);
    printf("ok  --push-note 64 queued one NOTE_ON (a=%u b=%u)\n", queued_note, queued_vel);

    /* 2. --push-all-off queues a single ALL_OFF. */
    CHECK(run_cli(bin, shared, "--push-all-off", -1) == 0,
          "--push-all-off did not exit 0 (%s)", bin);
    sh = hurukey_shared_open(shared, 0);
    CHECK(sh != NULL, "could not reopen %s after all-off", shared);
    if (!sh) return 1;
    memset(&ev, 0, sizeof(ev));
    CHECK(hurukey_shared_pop_event(sh, &ev) != 0, "the ring holds no event after --push-all-off");
    CHECK(ev.type == HUK_EV_ALL_OFF, "queued event type %u (want ALL_OFF %d)",
          (unsigned)ev.type, (int)HUK_EV_ALL_OFF);
    CHECK(hurukey_shared_pop_event(sh, &ev) == 0, "exactly one event must be queued per call");
    hurukey_shared_close(sh);
    printf("ok  --push-all-off queued one ALL_OFF\n");

    /* 3. A note number outside 0..127 is refused and queues nothing. */
    CHECK(run_cli(bin, shared, "--push-note", 200) != 0, "--push-note 200 was accepted");
    sh = hurukey_shared_open(shared, 0);
    CHECK(sh != NULL, "could not reopen %s after the bad note", shared);
    if (sh) {
        CHECK(hurukey_shared_pop_event(sh, &ev) == 0, "a refused --push-note still queued an event");
        hurukey_shared_close(sh);
    }
    printf("ok  --push-note 200 is refused and queues nothing\n");

    unlink(shared); unlink(lock); rmdir(tmp);

    if (failures) { fprintf(stderr, "%d/%d checks failed\n", failures, checks); return 1; }
    printf("all cli-push checks passed (%d)\n", checks);
    return 0;
}
