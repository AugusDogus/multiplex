#ifndef MPX_CONSOLE_LANGUAGE_H
#define MPX_CONSOLE_LANGUAGE_H

/* The language a console is set to, for MpxConsoleHooks.language, from the
 * number its own system gives it. NULL when that is none of these. */

#include <stddef.h>

typedef enum MpxConsoleLanguages {
  MPX_LANGUAGES_GAMECUBE = 0,
  MPX_LANGUAGES_WII,
  MPX_LANGUAGES_DREAMCAST,
  MPX_LANGUAGES_XBOX,
  MPX_LANGUAGES_PLAYSTATION /* 3 and 4 */
} MpxConsoleLanguages;

static inline const char *mpx_console_language(MpxConsoleLanguages of, int n) {
  static const char *const codes[][31] = {
      [MPX_LANGUAGES_GAMECUBE] = {"en", "de", "fr", "es", "it", "nl"},
      [MPX_LANGUAGES_WII] = {"ja", "en", "de", "fr", "es", "it", "nl", "zh",
                             "zh", "ko"},
      [MPX_LANGUAGES_DREAMCAST] = {"ja", "en", "de", "fr", "es", "it"},
      [MPX_LANGUAGES_XBOX] = {NULL, "en", "ja", "de", "fr", "es", "it", "ko",
                              "zh", "pt"},
      [MPX_LANGUAGES_PLAYSTATION] = {"ja", "en", "fr", "es", "de", "it", "nl",
                                     "pt", "ru", "ko", "zh", "zh", "fi", "sv",
                                     "da", "no", "pl", "pt", "en", "tr", "es",
                                     "ar", "fr", "cs", "hu", "el", "ro", "th",
                                     "vi", "id"}};
  return n >= 0 && n < 31 ? codes[of][n] : NULL;
}

#endif
