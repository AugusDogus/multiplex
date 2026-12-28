/* What titles start with: the cases every Multiplex app shares, what is stored,
 * and the panel that changes it. Arguments: playback-preferences.vectors.json
 * and languages.json of the web app. */
#include "../src/mpx_plex_internal.h"
#include "../src/mpx_ui.h"
#include "mpx_settings.h"

#include <stdio.h>
#include <string.h>

static int g_failures;
#define EXPECT(cond, ...)                                                      \
  do {                                                                         \
    if (!(cond)) {                                                             \
      ++g_failures;                                                            \
      fprintf(stderr, "FAIL: %s:%d: ", __FILE__, __LINE__);                    \
      fprintf(stderr, __VA_ARGS__);                                            \
      fputc('\n', stderr);                                                     \
    }                                                                          \
  } while (0)

static MpxApp app;
static MpxDrawList list;
static char file[64 * 1024];

static MpxStrSlice read_file(const char *path) {
  FILE *f = fopen(path, "rb");
  const size_t n = f != NULL ? fread(file, 1u, sizeof(file) - 1u, f) : 0u;
  EXPECT(n > 0u && n + 1u < sizeof(file), "read all of %s", path);
  if (f != NULL)
    (void)fclose(f);
  file[n] = '\0';
  return mpx_slice_from_cstr(file);
}

static void read(MpxStrSlice obj, const char *key, char out[80]) {
  if (mpx_json_find_str(obj, key, out, 80u) != MPX_OK)
    out[0] = '\0';
}

/* null is none. */
static uint32_t expected(MpxStrSlice obj, const char *key) {
  uint64_t id = 0u;
  (void)mpx_json_find_u64(obj, key, &id);
  return (uint32_t)id;
}

static void test_shared_cases(const char *path) {
  static const char *const shows[] = {"plex", "always", "foreign", "never"};
  MpxStrSlice cases, one;
  bool first = true;
  size_t count = 0u;
  EXPECT(mpx_json_find_value(read_file(path), "cases", &cases) == MPX_OK,
         "there are cases");
  while (mpx_json_array_next(&cases, &first, &one) == MPX_OK) {
    char name[80], word[80];
    MpxStrSlice wants, streams, expect;
    MpxDetail detail = {0};
    MpxSettings settings = {.show = MPX_SUBTITLES_MODES};
    read(one, "name", name);
    EXPECT(mpx_json_find_value(one, "preferences", &wants) == MPX_OK &&
               mpx_json_find_value(one, "streams", &streams) == MPX_OK &&
               mpx_json_find_value(one, "expect", &expect) == MPX_OK,
           "%s is complete", name);
    read(wants, "audio", word);
    settings.audio = mpx_language_of(word);
    EXPECT((word[0] != '\0') == (settings.audio != 0u), "%s: audio %s", name, word);
    read(wants, "subtitles", word);
    settings.subtitles = mpx_language_of(word);
    EXPECT((word[0] != '\0') == (settings.subtitles != 0u), "%s: subtitles %s",
           name, word);
    read(wants, "show", word);
    for (uint8_t i = 0u; i < 4u; ++i)
      if (!strcmp(word, shows[i]))
        settings.show = i;
    EXPECT(settings.show < MPX_SUBTITLES_MODES, "%s: show %s", name, word);
    read(one, "device", word);
    mpx_px_read_streams(streams, &detail);
    const MpxTracks got =
        mpx_tracks_of_settings(&settings, mpx_language_of(word), detail.streams,
                               detail.stream_count);
    const uint32_t audio = got.audio != NULL ? got.audio->id : 0u;
    const uint32_t subtitle = got.subtitle != NULL ? got.subtitle->id : 0u;
    EXPECT(audio == expected(expect, "audio") &&
               subtitle == expected(expect, "subtitle"),
           "%s: audio %u and subtitle %u", name, (unsigned)audio,
           (unsigned)subtitle);
    ++count;
  }
  EXPECT(count == 29u, "%zu cases", count);
  printf("  [PASS] %zu shared cases of what titles start with\n", count);
}

static void test_languages(const char *path) {
  MpxStrSlice all = read_file(path), one, codes, code;
  bool first = true;
  size_t count = 0u;
  while (mpx_json_array_next(&all, &first, &one) == MPX_OK) {
    char name[80], tag[80];
    ++count;
    read(one, "name", name);
    read(one, "tag", tag);
    EXPECT(!strcmp(mpx_language_name(count), name) &&
               mpx_language_of(tag) == count && mpx_language_named(name) == count,
           "language %zu is %s, not %s", count, name, mpx_language_name(count));
    EXPECT(mpx_json_find_value(one, "codes", &codes) == MPX_OK, "%s codes", name);
    for (bool start = true; mpx_json_array_next(&codes, &start, &code) == MPX_OK;) {
      char text[8] = "";
      EXPECT(code.len > 2u && code.len < 8u, "%s has a code", name);
      memcpy(text, code.ptr + 1, code.len - 2u); /* Without its quotes. */
      EXPECT(mpx_language_of(text) == count, "%s is %s", text, name);
    }
  }
  EXPECT(count == MPX_LANGUAGES, "%zu languages", count);
  EXPECT(mpx_language_of("pt-BR") == mpx_language_of("por") &&
             mpx_language_of("NB_no") == mpx_language_of("no") &&
             mpx_language_of("und") == 0u && mpx_language_of("") == 0u &&
             mpx_language_of(NULL) == 0u && mpx_language_of("e") == 0u &&
             mpx_language_named("") == 0u && mpx_language_named("Germanic") == 0u,
         "regions, case and what is no language");
  printf("  [PASS] the web's %zu languages\n", count);
}

static void start(MpxTier tier) {
  const MpxAppConfig cfg = {"gamecube", "gc-01", tier, 0u, MPX_PAD_GAMECUBE, false};
  EXPECT(mpx_app_init(&app, &cfg, 1000u) == MPX_OK &&
             mpx_app_seed_demo(&app) == MPX_OK,
         "start");
  app.is_demo_mode = false;
}

static void test_storage(void) {
  static const uint32_t ATTIC = 0x9e3779b9u, CELLAR = 0x7f4a7c15u;
  char text[MPX_SETTINGS_TEXT];
  start(MPX_TIER_2);
  app.server_hash = ATTIC;
  app.settings = (MpxSettings){.quality_home = 1u,
                               .quality_away = 4u,
                               .audio = mpx_language_of("fil"),
                               .subtitles = mpx_language_of("yue"),
                               .show = MPX_SUBTITLES_FOREIGN,
                               .play_one = true};
  for (uint32_t part = 1u; part <= MPX_APP_PICKS; ++part) {
    app.detail.part_id = part;
    mpx_settings_picked(&app);
  }
  app.detail.part_id = 1u; /* Again, so it is the newest now. */
  mpx_settings_picked(&app);
  app.detail.part_id = MPX_APP_PICKS + 1u;
  mpx_settings_picked(&app);
  EXPECT(app.settings_changed && app.settings.pick_count == MPX_APP_PICKS,
         "as many picks as there is room for");
  const size_t len = mpx_settings_write(&app, text);
  EXPECT(len == strlen(text) && len < MPX_SETTINGS_TEXT, "%zu bytes", len);
  const MpxSettings kept = app.settings;

  start(MPX_TIER_2);
  mpx_settings_read(&app, text);
  EXPECT(app.settings.quality_home == 1u && app.settings.quality_away == 4u &&
             app.settings.audio == kept.audio &&
             app.settings.subtitles == kept.subtitles &&
             app.settings.show == kept.show && app.settings.play_one &&
             app.settings.pick_count == kept.pick_count &&
             !memcmp(app.settings.picks, kept.picks, sizeof(kept.picks)),
         "a restart keeps all of it");
  /* A pick is the server's and the part's, and the oldest one is gone. */
  const struct {
    uint32_t server, part;
    bool known;
  } picks[] = {{ATTIC, 1u, true},  {ATTIC, 2u, false}, {ATTIC, 3u, true},
               {CELLAR, 3u, false}, {ATTIC, MPX_APP_PICKS + 1u, true}};
  app.settings.show = MPX_SUBTITLES_NEVER;
  app.detail.stream_count = 1u;
  app.detail.streams[0] =
      (MpxStream){.type = MPX_STREAM_SUBTITLE, .id = 1u, .selected = true};
  for (size_t i = 0u; i < sizeof(picks) / sizeof(picks[0]); ++i) {
    app.server_hash = picks[i].server;
    app.detail.part_id = picks[i].part;
    EXPECT((mpx_app_tracks(&app).subtitle != NULL) == picks[i].known,
           "server %u part %u", (unsigned)picks[i].server,
           (unsigned)picks[i].part);
  }

  /* From another version: what it does not know stays as it is. */
  start(MPX_TIER_2);
  app.settings.quality_home = 2u;
  mpx_settings_read(&app, "home 99000 4320\naway\nshow sometimes\naudio tlh\n"
                          "colour red\n\nsubtitles de\npicks 0000002axyz\nnext");
  EXPECT(app.settings.quality_home == 2u && app.settings.quality_away == 0u &&
             app.settings.show == MPX_SUBTITLES_PLEX && app.settings.audio == 0u &&
             app.settings.subtitles == mpx_language_of("de") &&
             app.settings.pick_count == 1u && app.settings.picks[0] == 42u &&
             !app.settings.play_one,
         "unknown values count as not stored");
  mpx_settings_read(&app, "");
  printf("  [PASS] stored settings, %zu bytes at most\n", len);
}

static bool says(const char *part) {
  for (size_t i = 0u; i < list.cmd_count; ++i)
    if (list.cmds[i].type == MPX_DRAW_GLYPH_RUN &&
        strstr(&list.text_arena[list.cmds[i].data.glyph_run.text_offset], part))
      return true;
  return false;
}

static void press(uint32_t button) {
  const MpxInputState input = {.buttons_pressed = button};
  EXPECT(mpx_app_tick(&app, &input, app.now_ms + 50u) == MPX_OK &&
             mpx_app_render(&app, &list, 16667u) == MPX_OK,
         "tick and draw");
}

static void choose(const char *label) {
  for (int i = 0; i < 50; ++i)
    press(MPX_BTN_UP);
  for (int i = 0; i < 50 && !mpx_panel_focused(&app, label); ++i)
    press(MPX_BTN_DOWN);
  EXPECT(mpx_panel_focused(&app, label) && says(label), "%s can be chosen", label);
  press(MPX_BTN_ACCEPT);
}

static void test_panel(void) {
  static const MpxTier tiers[] = {MPX_TIER_2, MPX_TIER_3, MPX_TIER_4};
  static const char *const names[] = {"Quality at Home", "Quality Away",
                                      "Audio Language",  "Subtitle Language",
                                      "Show Subtitles",  "Auto Play"};
  for (size_t t = 0u; t < 3u; ++t) {
    const char *labels[8];
    start(tiers[t]);
    mpx_panel_open(&app, MPX_PANEL_PROFILE);
    choose("Playback");
    EXPECT(mpx_app_panel_labels(&app, labels, 8u) == 6u, "six settings");
    for (size_t i = 0u; i < 6u; ++i)
      EXPECT(!strcmp(labels[i], names[i]) && says(names[i]), "%zu is %s", i,
             names[i]);
    EXPECT(says("For this device only") && says("Set by Plex") && says("On"),
           "what they are set to, and that they stay here");
    choose("Quality Away");
    EXPECT(says("Everywhere else"), "says where that is");
    EXPECT(mpx_app_panel_labels(&app, labels, 8u) == app.quality_count,
           "the qualities of the player");
    choose(app.quality_labels[2]);
    choose("Audio Language");
    choose("Vietnamese");
    choose("Subtitle Language");
    choose("Japanese");
    choose("Show Subtitles");
    choose("With Foreign Audio");
    EXPECT(app.settings_changed && mpx_panel_top(&app) == MPX_PANEL_PLAYBACK &&
               says("Vietnamese") && says("Japanese") && says("With Foreign Audio"),
           "each choice shows in the list");
    choose("Auto Play");
    EXPECT(app.settings.play_one && says("Off"), "Auto Play turns off here too");
    EXPECT(app.settings.quality_home == 0u && app.settings.quality_away == 2u &&
               app.settings.audio == mpx_language_of("vi") &&
               app.settings.subtitles == mpx_language_of("ja") &&
               app.settings.show == MPX_SUBTITLES_FOREIGN,
           "and is what titles start with");
    press(MPX_BTN_BACK);
    choose("About Multiplex");
    EXPECT(says("Version 2.0.0") && says("not affiliated") && says("github.com"),
           "About says what this is, and whose it is not");
    press(MPX_BTN_BACK);
    EXPECT(mpx_panel_top(&app) == MPX_PANEL_PROFILE, "Back leaves it");
    app.panel_depth = 0u;
    (void)mpx_app_set_screen(&app, MPX_SCREEN_PIN_AUTH);
    press(0u);
    EXPECT(says("not affiliated"), "so does the sign-in page");
  }
  start(MPX_TIER_4);
  app.quality_count = 1u;
  const char *labels[8];
  mpx_panel_open(&app, MPX_PANEL_PLAYBACK);
  EXPECT(mpx_app_panel_labels(&app, labels, 8u) == 4u, "one quality is no choice");
  printf("  [PASS] the Playback and About panels\n");
}

/* A quality picked in the player lasts through what follows by itself. */
static void test_quality(void) {
  start(MPX_TIER_2);
  MpxCatalogItem episodes[3] = {0};
  for (uint32_t i = 0u; i < 3u; ++i) {
    episodes[i] = (MpxCatalogItem){.type = MPX_ITEM_EPISODE,
                                   .kind = MPX_MEDIA_TV,
                                   .duration_ms = 6000000u,
                                   .season = 1u,
                                   .episode = i + 1u};
    snprintf(episodes[i].rating_key, sizeof(episodes[i].rating_key), "70%u",
             (unsigned)i);
    strcpy(episodes[i].parent_key, "70");
  }
  app.settings.quality_home = 1u;
  app.settings.quality_away = 3u;
  mpx_app_play(&app, &episodes[0], 0u);
  EXPECT(app.quality == 3u, "away");
  app.server_local = true;
  mpx_app_play(&app, &episodes[0], 0u);
  EXPECT(app.quality == 1u, "at home");
  for (uint32_t i = 0u; i < 3u; ++i)
    mpx_list_put(&app.episodes.list, app.episodes.items, i, &episodes[i]);
  app.episodes.list.total = 3u;
  app.episodes.list.load = MPX_LOAD_READY;
  app.quality = 4u;
  mpx_app_retry_player(&app);
  EXPECT(app.quality == 4u, "trying again keeps a pick");
  mpx_app_finish_player(&app);
  EXPECT(!strcmp(app.playing.rating_key, "701") && app.quality == 4u,
         "and so does the next episode");
  mpx_app_play(&app, &episodes[2], 0u);
  EXPECT(app.quality == 1u, "what the viewer opens does not");
  app.quality = 4u;
  mpx_app_stop_player(&app);
  mpx_app_open_room(&app, &episodes[0], NULL);
  EXPECT(app.quality == 1u, "nor does a room");
  printf("  [PASS] which quality a title starts in\n");
}

int main(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: %s <vectors.json> <languages.json>\n", argv[0]);
    return 2;
  }
  test_shared_cases(argv[1]);
  test_languages(argv[2]);
  test_storage();
  test_panel();
  test_quality();
  if (g_failures != 0)
    fprintf(stderr, "%d settings checks failed\n", g_failures);
  return g_failures == 0 ? 0 : 1;
}
