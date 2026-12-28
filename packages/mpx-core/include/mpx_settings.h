#ifndef MPX_SETTINGS_H
#define MPX_SETTINGS_H

#include "mpx_app.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What titles start with on this console: MpxSettings in mpx_app.h. Every
 * Multiplex app has the same ones and decides the same way, by the cases in
 * spec/conformance/playback-preferences.vectors.json. */

/* A language is a number from 1 to MPX_LANGUAGES, by name, and 0 is none. */
enum { MPX_LANGUAGES = 45 };
/* "Set by Plex" for none. */
const char *mpx_language_name(size_t language);
/* From any code for it: "ger", "deu", "de" or "de-AT". NULL is none. */
uint8_t mpx_language_of(const char *code);
uint8_t mpx_language_named(const char *name);

const char *mpx_show_subtitles_name(size_t mode);

/* The audio and subtitles of a title, or NULL for none. */
typedef struct MpxTracks {
  const MpxStream *audio, *subtitle;
} MpxTracks;
/* What the server plays if nobody says otherwise. */
MpxTracks mpx_tracks_of_server(const MpxStream *streams, size_t count);
/* What the settings make of that. Without a track in a preferred language the
 * server's choice stays. device is the console's own language, if known. */
MpxTracks mpx_tracks_of_settings(const MpxSettings *settings, uint8_t device,
                                 const MpxStream *streams, size_t count);
/* What the title in app->detail starts with. */
MpxTracks mpx_app_tracks(const MpxApp *app);

/* The viewer chose tracks for that title in the player, which counts from then
 * on instead of the settings. */
void mpx_settings_picked(MpxApp *app);

/* Between two titles the viewer opens, the quality is the one in the settings. */
void mpx_settings_use_quality(MpxApp *app);

/* As lines of text, for storage. Never longer than MPX_SETTINGS_TEXT. */
enum { MPX_SETTINGS_TEXT = 1000 };
size_t mpx_settings_write(const MpxApp *app, char out[MPX_SETTINGS_TEXT]);
/* What is missing or unknown stays as it is. */
void mpx_settings_read(MpxApp *app, const char *text);

#ifdef __cplusplus
}
#endif
#endif
