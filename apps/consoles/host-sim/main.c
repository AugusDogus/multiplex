#define _POSIX_C_SOURCE 200809L
/*
 * Host reference presenter. Without a server it draws every page at every tier
 * from fixed data and runs the 480i and HD checks on each. With --live-server
 * it tours a real or emulated server through the shared console runner.
 */
#include "live_tour.h"
#include "scenes.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static const struct {
  MpxTier tier;
  const char *platform;
  MpxPad pad;
} tiers[] = {{MPX_TIER_4, "gamecube-host-sim", MPX_PAD_GAMECUBE},
             {MPX_TIER_3, "switch-host-sim", MPX_PAD_SWITCH},
             {MPX_TIER_2, "ps5-host-sim", MPX_PAD_PLAYSTATION}};
enum { TIERS = sizeof(tiers) / sizeof(tiers[0]) };

static bool draw_scenes(size_t t, const char *out_dir) {
  static MpxApp app;
  static MpxDrawList list;
  static SimRaster raster;
  const MpxLayoutMetrics m = mpx_layout_for_tier(tiers[t].tier);
  bool ok = sim_init(&raster, (uint32_t)m.viewport.w, (uint32_t)m.viewport.h,
                     tiers[t].tier == MPX_TIER_4);
  const MpxAppConfig cfg = {tiers[t].platform, "livingroom", tiers[t].tier, 0u,
                            tiers[t].pad};
  /* Draw every scene even after one fails, so a run reports them all. */
  bool passed = ok;
  for (size_t i = 0u; ok && i < scene_count; ++i) {
    char label[64], path[600];
    snprintf(label, sizeof(label), "tier%u-%s", (unsigned)tiers[t].tier,
             scenes[i].name);
    snprintf(path, sizeof(path), "%s/%s.png", out_dir, label);
    (void)mpx_app_init(&app, &cfg, 1000u);
    (void)mpx_app_seed_demo(&app);
    scenes[i].open(&app);
    MpxStatus st = mpx_app_render(&app, &list, 16667u);
    if (st != MPX_OK)
      fprintf(stderr, "ERROR: %s did not render (%d)\n", label, (int)st);
    if (st != MPX_OK || !sim_check(&raster, &list, label, path))
      passed = false;
  }
  sim_free(&raster);
  return passed;
}

/* mkdir -p for the output directory. */
static bool ensure_dir(const char *path) {
  char buf[400];
  size_t n = strlen(path);
  if (n == 0u || n >= sizeof(buf))
    return false;
  memcpy(buf, path, n + 1u);
  for (char *p = buf + 1;; ++p) {
    if (*p != '/' && *p != '\0')
      continue;
    char saved = *p;
    *p = '\0';
    if (mkdir(buf, 0755) != 0 && errno != EEXIST) {
      fprintf(stderr, "ERROR: cannot create %s: %s\n", buf, strerror(errno));
      return false;
    }
    *p = saved;
    if (saved == '\0')
      return true;
  }
}

/* A token given as a file never shows in a process list or a log. */
static const char *read_secret(const char *path, char *out, size_t cap) {
  FILE *f = fopen(path, "rb");
  if (f == NULL) {
    fprintf(stderr, "ERROR: cannot read %s\n", path);
    return NULL;
  }
  size_t n = fread(out, 1u, cap - 1u, f);
  (void)fclose(f);
  out[n] = '\0';
  out[strcspn(out, "\r\n")] = '\0';
  return out;
}

int main(int argc, char **argv) {
  static char token[256], account[256];
  TourOptions tour = {.out_dir = "out", .play = true};
  for (int i = 1; i < argc; ++i) {
    const char *arg = argv[i], *value = i + 1 < argc ? argv[i + 1] : NULL;
    if (!strcmp(arg, "--auto-approve-emulate")) {
      tour.auto_approve = true;
    } else if (!strcmp(arg, "--no-play")) {
      tour.play = false;
    } else if (arg[0] != '-') {
      tour.out_dir = arg;
    } else if (value != NULL && !strcmp(arg, "--out-dir")) {
      tour.out_dir = argv[++i];
    } else if (value != NULL && !strcmp(arg, "--live-server")) {
      tour.server = argv[++i];
    } else if (value != NULL && !strcmp(arg, "--token")) {
      tour.token = argv[++i];
    } else if (value != NULL && !strcmp(arg, "--token-file")) {
      tour.token = read_secret(argv[++i], token, sizeof(token));
    } else if (value != NULL && !strcmp(arg, "--account-token-file")) {
      tour.account_token = read_secret(argv[++i], account, sizeof(account));
    } else {
      fprintf(stderr,
              "Usage: %s [out_dir | --out-dir <dir>] [--live-server <url>\n"
              "  [--token <t> | --token-file <f> [--account-token-file <f>]]\n"
              "  [--auto-approve-emulate] [--no-play]]\n",
              argv[0]);
      return 1;
    }
  }
  if (!ensure_dir(tour.out_dir))
    return 1;
  /* Tiers share nothing, so each gets a process. */
  bool ok = true;
  pid_t children[TIERS];
  fflush(stdout);
  for (size_t t = 0u; t < TIERS; ++t) {
    children[t] = fork();
    if (children[t] < 0)
      return 1;
    if (children[t] == 0) {
      bool passed = tour.server != NULL
                        ? live_tour(&tour, tiers[t].tier, tiers[t].pad)
                        : draw_scenes(t, tour.out_dir);
      fflush(stdout);
      _exit(passed ? 0 : 1);
    }
  }
  for (size_t t = 0u; t < TIERS; ++t) {
    int status = 0;
    if (waitpid(children[t], &status, 0) != children[t] ||
        !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
      fprintf(stderr, "HOST-SIM TIER %u FAILED\n", (unsigned)tiers[t].tier);
      ok = false;
    }
  }
  printf(ok ? "\nALL HOST-SIM RENDERS & 480i DEGRADATION GATES PASSED.\n"
            : "\nHOST-SIM GATE FAILED!\n");
  return ok ? 0 : 1;
}
