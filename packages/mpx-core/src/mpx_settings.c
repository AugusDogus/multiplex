#include "mpx_settings.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* The languages of apps/web/src/client/languages.json, each with the ways Plex
 * writes it. The first is the one it is stored by. */
static const struct {
  char name[12], codes[22];
} languages[MPX_LANGUAGES] = {
    {"Arabic", "ar ara"},
    {"Bengali", "bn ben"},
    {"Bulgarian", "bg bul"},
    {"Cantonese", "yue"},
    {"Catalan", "ca cat"},
    {"Chinese", "zh zho chi cmn"},
    {"Croatian", "hr hrv"},
    {"Czech", "cs ces cze"},
    {"Danish", "da dan"},
    {"Dutch", "nl nld dut"},
    {"English", "en eng"},
    {"Estonian", "et est"},
    {"Filipino", "fil tl tgl"},
    {"Finnish", "fi fin"},
    {"French", "fr fra fre"},
    {"German", "de deu ger"},
    {"Greek", "el ell gre"},
    {"Hebrew", "he heb iw"},
    {"Hindi", "hi hin"},
    {"Hungarian", "hu hun"},
    {"Icelandic", "is isl ice"},
    {"Indonesian", "id ind in"},
    {"Italian", "it ita"},
    {"Japanese", "ja jpn"},
    {"Korean", "ko kor"},
    {"Latvian", "lv lav"},
    {"Lithuanian", "lt lit"},
    {"Malay", "ms msa may"},
    {"Norwegian", "no nor nob nno nb nn"},
    {"Persian", "fa fas per"},
    {"Polish", "pl pol"},
    {"Portuguese", "pt por"},
    {"Romanian", "ro ron rum"},
    {"Russian", "ru rus"},
    {"Serbian", "sr srp"},
    {"Slovak", "sk slk slo"},
    {"Slovenian", "sl slv"},
    {"Spanish", "es spa"},
    {"Swedish", "sv swe"},
    {"Tamil", "ta tam"},
    {"Telugu", "te tel"},
    {"Thai", "th tha"},
    {"Turkish", "tr tur"},
    {"Ukrainian", "uk ukr"},
    {"Vietnamese", "vi vie"},
};

static const struct {
  const char *name, *stored;
} modes[MPX_SUBTITLES_MODES] = {
    [MPX_SUBTITLES_PLEX] = {"Set by Plex", "plex"},
    [MPX_SUBTITLES_ALWAYS] = {"Always", "always"},
    [MPX_SUBTITLES_FOREIGN] = {"With Foreign Audio", "foreign"},
    [MPX_SUBTITLES_NEVER] = {"Never", "never"},
};

static char lower(char c) {
  return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

const char *mpx_language_name(size_t language) {
  return language > 0u && language <= MPX_LANGUAGES
             ? languages[language - 1u].name
             : "Set by Plex";
}

const char *mpx_show_subtitles_name(size_t mode) {
  return modes[mode < MPX_SUBTITLES_MODES ? mode : 0u].name;
}

uint8_t mpx_language_of(const char *code) {
  char word[8];
  size_t len = code != NULL ? strcspn(code, "-_") : 0u;
  if (len == 0u || len >= sizeof(word))
    return 0u;
  for (size_t i = 0u; i < len; ++i)
    word[i] = lower(code[i]);
  for (uint8_t i = 0u; i < MPX_LANGUAGES; ++i)
    for (const char *at = languages[i].codes; *at != '\0';) {
      const size_t n = strcspn(at, " ");
      if (n == len && !memcmp(at, word, len))
        return (uint8_t)(i + 1u);
      at += n + (at[n] == ' ');
    }
  return 0u;
}

uint8_t mpx_language_named(const char *name) {
  for (uint8_t i = 0u; i < MPX_LANGUAGES; ++i) {
    const char *a = languages[i].name, *b = name;
    while (*a != '\0' && lower(*a) == lower(*b))
      ++a, ++b;
    if (*a == '\0' && *b == '\0')
      return (uint8_t)(i + 1u);
  }
  return 0u;
}

/* ---- Tracks --------------------------------------------------------------- */

typedef struct Streams {
  const MpxStream *all;
  size_t count;
} Streams;

/* The one the server has set if it is in that language, else a plain one before
 * one for the hard of hearing, and that before forced ones and commentaries. */
static const MpxStream *in_language(Streams s, int type, uint8_t language,
                                    const MpxStream *set) {
  const MpxStream *best = NULL;
  unsigned best_rank = 4u;
  for (size_t i = 0u; language != 0u && i < s.count; ++i) {
    const MpxStream *track = &s.all[i];
    if ((int)track->type != type || track->language != language)
      continue;
    const unsigned rank = track == set                           ? 0u
                          : track->forced || track->commentary   ? 3u
                          : track->hearing_impaired              ? 2u
                                                                 : 1u;
    if (rank < best_rank) {
      best = track;
      best_rank = rank;
    }
  }
  return best;
}

static const MpxStream *any_subtitle(Streams s, uint8_t device) {
  const MpxStream *track = in_language(s, MPX_STREAM_SUBTITLE, device, NULL);
  for (size_t i = 0u; track == NULL && i < s.count; ++i)
    if (s.all[i].type == MPX_STREAM_SUBTITLE && s.all[i].usual)
      track = &s.all[i];
  for (size_t i = 0u; track == NULL && i < s.count; ++i)
    if (s.all[i].type == MPX_STREAM_SUBTITLE && !s.all[i].forced)
      track = &s.all[i];
  return track;
}

MpxTracks mpx_tracks_of_server(const MpxStream *streams, size_t count) {
  MpxTracks set = {0};
  const MpxStream *usual = NULL, *first = NULL;
  for (size_t i = 0u; i < count; ++i) {
    const MpxStream *track = &streams[i];
    if (track->type == MPX_STREAM_SUBTITLE) {
      if (track->selected && set.subtitle == NULL)
        set.subtitle = track;
      continue;
    }
    if (track->selected && set.audio == NULL)
      set.audio = track;
    if (track->usual && usual == NULL)
      usual = track;
    if (first == NULL)
      first = track;
  }
  if (set.audio == NULL)
    set.audio = usual != NULL ? usual : first;
  return set;
}

MpxTracks mpx_tracks_of_settings(const MpxSettings *settings, uint8_t device,
                                 const MpxStream *streams, size_t count) {
  const Streams all = {streams, count};
  const MpxTracks set = mpx_tracks_of_server(streams, count);
  MpxTracks out = {.audio = in_language(all, MPX_STREAM_AUDIO, settings->audio,
                                        set.audio)};
  if (out.audio == NULL)
    out.audio = set.audio;
  const MpxStream *wanted =
      in_language(all, MPX_STREAM_SUBTITLE, settings->subtitles, set.subtitle);
  if (wanted == NULL)
    wanted = set.subtitle;
  bool shows = false;
  switch ((MpxShowSubtitles)settings->show) {
  case MPX_SUBTITLES_NEVER:
    return out;
  case MPX_SUBTITLES_ALWAYS:
    shows = true;
    break;
  case MPX_SUBTITLES_FOREIGN: {
    /* Not in the preferred language, or without one in the console's. */
    const uint8_t own = settings->audio != 0u ? settings->audio : device;
    shows = out.audio != NULL && out.audio->language != 0u && own != 0u &&
            out.audio->language != own;
    /* Forced ones translate only what is foreign in the film. */
    if (!shows)
      wanted = set.subtitle != NULL && set.subtitle->forced ? set.subtitle : NULL;
    break;
  }
  case MPX_SUBTITLES_PLEX:
  case MPX_SUBTITLES_MODES:
    if (set.subtitle == NULL)
      wanted = NULL;
    break;
  }
  out.subtitle = wanted == NULL && shows ? any_subtitle(all, device) : wanted;
  return out;
}

/* ---- Tracks chosen in the player ------------------------------------------ */

/* One number for a server and the part of a title on it, since every server
 * numbers its own. */
static uint32_t video_of(const MpxApp *app) {
  uint32_t hash = app->server_hash;
  for (unsigned shift = 0u; shift < 32u; shift += 8u)
    hash = (hash ^ ((app->detail.part_id >> shift) & 0xFFu)) * 16777619u;
  return hash;
}

static bool has_pick(const MpxApp *app) {
  const uint32_t video = video_of(app);
  for (size_t i = 0u; i < app->settings.pick_count; ++i)
    if (app->settings.picks[i] == video)
      return true;
  return false;
}

static void add_pick(MpxSettings *s, uint32_t video) {
  size_t kept = 0u;
  for (size_t i = 0u; i < s->pick_count; ++i)
    if (s->picks[i] != video)
      s->picks[kept++] = s->picks[i];
  if (kept == MPX_APP_PICKS)
    memmove(&s->picks[0], &s->picks[1], --kept * sizeof(s->picks[0]));
  s->picks[kept++] = video;
  s->pick_count = (uint8_t)kept;
}

void mpx_settings_picked(MpxApp *app) {
  add_pick(&app->settings, video_of(app));
  app->settings_changed = true;
}

MpxTracks mpx_app_tracks(const MpxApp *app) {
  const MpxDetail *d = &app->detail;
  return has_pick(app) ? mpx_tracks_of_server(d->streams, d->stream_count)
                       : mpx_tracks_of_settings(&app->settings, app->language,
                                                d->streams, d->stream_count);
}

void mpx_settings_use_quality(MpxApp *app) {
  app->quality = app->server_local ? app->settings.quality_home
                                   : app->settings.quality_away;
}

/* ---- Storage -------------------------------------------------------------- */

size_t mpx_settings_write(const MpxApp *app, char out[MPX_SETTINGS_TEXT]) {
  const MpxSettings *s = &app->settings;
  const MpxQuality home = app->qualities[s->quality_home],
                   away = app->qualities[s->quality_away];
  size_t n = (size_t)snprintf(
      out, MPX_SETTINGS_TEXT, "home %" PRIu32 " %u\naway %" PRIu32 " %u\n",
      home.kbps, (unsigned)home.h, away.kbps, (unsigned)away.h);
  const struct {
    const char *name;
    uint8_t language;
  } spoken[] = {{"audio", s->audio}, {"subtitles", s->subtitles}};
  for (size_t i = 0u; i < 2u; ++i)
    if (spoken[i].language != 0u) {
      const char *codes = languages[spoken[i].language - 1u].codes;
      n += (size_t)snprintf(out + n, MPX_SETTINGS_TEXT - n, "%s %.*s\n",
                            spoken[i].name, (int)strcspn(codes, " "), codes);
    }
  n += (size_t)snprintf(out + n, MPX_SETTINGS_TEXT - n, "show %s\nnext %s\npicks ",
                        modes[s->show].stored, s->play_one ? "off" : "on");
  for (size_t i = 0u; i < s->pick_count; ++i)
    n += (size_t)snprintf(out + n, MPX_SETTINGS_TEXT - n, "%08" PRIx32,
                          s->picks[i]);
  return n;
}

static void read_quality(const MpxApp *app, const char *value, uint8_t *out) {
  uint32_t kbps;
  unsigned h;
  if (sscanf(value, "%" SCNu32 " %u", &kbps, &h) != 2)
    return;
  for (uint8_t i = 0u; i < app->quality_count; ++i)
    if (app->qualities[i].kbps == kbps && app->qualities[i].h == h)
      *out = i;
}

static void read_picks(MpxSettings *s, const char *value) {
  uint32_t video;
  s->pick_count = 0u;
  while (strcspn(value, "\n") >= 8u && sscanf(value, "%8" SCNx32, &video) == 1) {
    add_pick(s, video);
    value += 8;
  }
}

void mpx_settings_read(MpxApp *app, const char *text) {
  MpxSettings *s = &app->settings;
  while (*text != '\0') {
    char name[12], value[24];
    const size_t line = strcspn(text, "\n"), word = strcspn(text, " \n");
    if (word < sizeof(name) && word < line) {
      memcpy(name, text, word);
      name[word] = '\0';
      const char *from = text + word + 1u;
      const size_t left = line - word - 1u;
      const size_t len = left < sizeof(value) ? left : sizeof(value) - 1u;
      memcpy(value, from, len);
      value[len] = '\0';
      const uint8_t language = mpx_language_of(value);
      if (!strcmp(name, "home"))
        read_quality(app, value, &s->quality_home);
      else if (!strcmp(name, "away"))
        read_quality(app, value, &s->quality_away);
      else if (!strcmp(name, "audio"))
        s->audio = language != 0u ? language : s->audio;
      else if (!strcmp(name, "subtitles"))
        s->subtitles = language != 0u ? language : s->subtitles;
      else if (!strcmp(name, "next"))
        s->play_one = !strcmp(value, "off");
      else if (!strcmp(name, "picks"))
        read_picks(s, from);
      else if (!strcmp(name, "show"))
        for (uint8_t i = 0u; i < MPX_SUBTITLES_MODES; ++i)
          if (!strcmp(value, modes[i].stored))
            s->show = i;
    }
    text += line + (text[line] == '\n');
  }
}
