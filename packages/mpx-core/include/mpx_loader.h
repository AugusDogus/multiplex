#ifndef MPX_LOADER_H
#define MPX_LOADER_H

#include "mpx_plex.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Fills MpxApp from Plex. Each step makes at most one blocking request, for
 * whatever the viewer asked for or can see, and only after the interface has
 * had a frame to show that it is waiting. */

typedef enum MpxLoaderEvent {
  MPX_LOADER_NONE = 0,
  MPX_LOADER_IDLE,      /* Nothing to load. */
  MPX_LOADER_TOKEN,     /* A new token is in use and should be saved. */
  MPX_LOADER_SIGNED_OUT /* The viewer signed out. */
} MpxLoaderEvent;

typedef enum MpxHomeStage {
  MPX_HOME_IDLE = 0,
  MPX_HOME_HUBS,
  MPX_HOME_ROOMS,
  MPX_HOME_ROOM_TITLES,
  MPX_HOME_CONTINUE,
  MPX_HOME_ROWS
} MpxHomeStage;

typedef struct MpxLoader {
  char together_url[256];
  MpxHomeStage stage;
  bool refreshing; /* Home is on screen and keeps its shelves meanwhile. */
  MpxPlexHub hubs[MPX_APP_HOME_SHELVES];
  size_t hub_count, hub_next;
  size_t place;    /* Where on Home the next of them goes. */
  bool on_now_due; /* What is on now has yet to get its shelf there. */
  uint64_t retry_ms, channels_retry_ms;
  MpxPlayList walk; /* Of a list too long to be loaded whole, */
  uint32_t walk_turn; /* for this turn of app->play_list. */
  MpxCatalogItem rows[MPX_APP_GRID_PAGE];
  uint32_t got; /* How many of them the last answer had. */
  MpxPlexNextRoom seen; /* Among the rooms, for the next episode of one. */
} MpxLoader;

/* Starts over: libraries, Home and the current page. */
void mpx_loader_reset(MpxLoader *loader, MpxApp *app, const char *together_url);
/* The same for a server that answers for the first time. What is known of it from
 * before, and the page the viewer opened meanwhile, stay until they are loaded. */
void mpx_loader_start(MpxLoader *loader, MpxApp *app, const char *together_url);
/* The libraries have been read: Home is next. */
void mpx_loader_go_on(MpxLoader *loader, MpxApp *app);
/* MPX_ERR_UNAUTHORIZED means the token was refused. Every other failure has
 * been shown to the viewer, or will be retried. */
MpxStatus mpx_loader_step(MpxLoader *loader, MpxPlexClient *client, MpxApp *app,
                          MpxLoaderEvent *out_event);
/* The shelf of Home that is at place n of its top the next time, as far as it is
 * worth keeping: an open room and what is on now will have changed. Or NULL. */
const MpxShelf *mpx_loader_home_top(const MpxLoader *loader, const MpxApp *app,
                                    size_t n);
/* Whether nothing on screen waits for the next step, so that its pictures may come
 * first. */
bool mpx_loader_may_wait(MpxLoader *loader, MpxApp *app);
/* Whether the next step would make a request. */
bool mpx_loader_wants(const MpxLoader *loader, const MpxApp *app);

#ifdef __cplusplus
}
#endif
#endif
