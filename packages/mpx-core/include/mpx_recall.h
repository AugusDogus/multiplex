#ifndef MPX_RECALL_H
#define MPX_RECALL_H

#include "mpx_app.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What a console remembers of whoever uses it: what they searched for, and which
 * libraries the menu lists, so that it is whole before the server answers. Both
 * go when they sign out. */

/* As lines of text, for storage. Never longer than MPX_RECALL_TEXT. */
enum { MPX_RECALL_TEXT = 1000 };

/* The searches of this profile, newest first. Returns how many. */
size_t mpx_recents(const MpxApp *app, const char *out[MPX_APP_RECENTS]);
/* Puts words first. The same ones, in any case, are not kept twice. */
void mpx_recents_add(MpxApp *app, const char *words);
/* Forgets those of this profile. */
void mpx_recents_clear(MpxApp *app);
/* When not all of them fit, the oldest stay out. */
size_t mpx_recents_write(const MpxApp *app, char out[MPX_RECALL_TEXT]);
void mpx_recents_read(MpxApp *app, const char *text);

/* The libraries and Live TV. Long names are cut when there are many. */
size_t mpx_menu_write(const MpxApp *app, char out[MPX_RECALL_TEXT]);
/* A line that makes no sense is left out. */
void mpx_menu_read(MpxApp *app, const char *text);

/* A shelf of Home with its first titles, as many as fit in cap, for the server and
 * the profile in use. Returns how long it is, or 0 for no shelf. */
enum { MPX_RECALL_HOME = 8000 };
size_t mpx_home_write(const MpxApp *app, const MpxShelf *shelf, char *out,
                      size_t cap);
/* Puts it after those Home has. Nothing that is for somebody else, or makes no
 * sense. */
void mpx_home_read(MpxApp *app, const char *text);

#ifdef __cplusplus
}
#endif
#endif
