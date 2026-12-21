#define _POSIX_C_SOURCE 200809L
#include "mpx_http.h"
#include "mpx_plex.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BUG "stale-claim-survives-blackhole"
#define TEST_ID "c11-watch-together"

typedef enum Coverage {
  NONE,
  SELF_ECHO,
  ROLLBACK,
  SOFT_NUDGE,
  HARD_SEEK,
  SOCIAL_EVICTION,
  LABEL_COUNT
} Coverage;

typedef struct Room {
  MpxSyncState peers[2];
  MpxSyncEvent confirmed;
  MpxSocialRing social;
  unsigned messages;
  bool planted;
  Coverage label;
  bool seen[LABEL_COUNT];
} Room;

static const char *const labels[LABEL_COUNT] = {
    [SELF_ECHO] = "self-echo",
    [ROLLBACK] = "blackhole-rollback",
    [SOFT_NUDGE] = "soft-nudge",
    [HARD_SEEK] = "hard-seek",
    [SOCIAL_EVICTION] = "social-eviction"};

static void open_room(Room *r, bool planted) {
  *r = (Room){.planted = planted};
  r->confirmed.position_ms = 10000;
  for (size_t i = 0; i < 2; ++i)
    mpx_sync_init(&r->peers[i], i ? "b" : "a", 0, false, 10000, 0,
                  mpx_drift_config_default());
  mpx_social_init(&r->social, 2, 2);
}

/* Silent transport. The actual Plex watchdog must send one probe and close. */
typedef struct Link {
  unsigned probes, closes;
} Link;

static MpxStatus silent_poll(void *ctx, uint32_t handle, uint8_t *buf,
                             size_t cap, size_t *len) {
  (void)ctx;
  (void)handle;
  (void)buf;
  (void)cap;
  *len = 0;
  return MPX_ERR_INCOMPLETE;
}

static MpxStatus probe(void *ctx, uint32_t handle, const uint8_t *buf,
                       size_t len) {
  (void)handle;
  Link *link = ctx;
  uint64_t ping;
  MpxStrSlice frame = {(const char *)buf, len};
  if (mpx_json_find_u64(frame, "Ping", &ping) != MPX_OK || ping != 15000)
    return MPX_ERR_PROTOCOL;
  ++link->probes;
  return MPX_OK;
}

static MpxStatus disconnect(void *ctx, uint32_t handle) {
  (void)handle;
  Link *link = ctx;
  ++link->closes;
  return MPX_OK;
}

static bool timed_out(MpxSyncState *sync) {
  Link link = {0};
  uint8_t buf[64];
  MpxPlexClient c = {.ws_connected = true,
                     .net = {.ctx = &link,
                             .ws_poll = silent_poll,
                             .ws_send = probe,
                             .ws_close = disconnect},
                     .io_buf = buf,
                     .io_cap = sizeof(buf)};
  mpx_plex_ws_set_liveness(&c, 15000, 5000);
  MpxSyncEvent event;
  return mpx_plex_ws_poll_sync(&c, sync, 0, &event) == MPX_ERR_INCOMPLETE &&
         mpx_plex_ws_poll_sync(&c, sync, 15000, &event) == MPX_ERR_INCOMPLETE &&
         mpx_plex_ws_poll_sync(&c, sync, 20000, &event) == MPX_ERR_TIMEOUT &&
         !c.ws_connected && link.probes == 1 && link.closes == 1;
}

static bool matches(const MpxSyncState *p, const MpxSyncEvent *room) {
  return p->authority == MPX_AUTH_CONFIRMED &&
         p->command_id == room->command_id &&
         p->position_ms == room->position_ms && p->paused == room->paused;
}

static const char *blackhole(Room *r, size_t i) {
  MpxSyncState *p = &r->peers[i];
  bool pending = p->authority == MPX_AUTH_CLAIMED;
  /* Plant the regression by disconnecting without giving poll the claimant. */
  if (!timed_out(r->planted ? NULL : p))
    return "silent-link-must-time-out";
  MpxParticipant members[] = {{1, "a", true, i != 0}, {2, "b", true, i != 1}};
  size_t order[2];
  if (mpx_elect_leaders(members, 2, order, 2) != 1 || order[0] != 1 - i)
    return "disconnected-leader-must-yield";
  members[i].is_present = true;
  if (mpx_elect_leaders(members, 2, order, 2) != 2 || order[0] != 0)
    return "leader-order-after-reconnect";
  bool restored = matches(p, &r->confirmed);
  if (!mpx_sync_apply(p, &r->confirmed).accepted || !restored)
    return "room-replay-after-blackhole";
  if (pending)
    r->label = ROLLBACK;
  return NULL;
}

static const char *social(Room *r) {
  MpxChatMessage chat = {0};
  MpxReactionEvent reaction = {0};
  snprintf(chat.id, sizeof(chat.id), "%u", ++r->messages);
  strcpy(reaction.id, chat.id);
  if (!mpx_social_push_chat(&r->social, &chat) ||
      mpx_social_push_chat(&r->social, &chat) ||
      !mpx_social_push_reaction(&r->social, &reaction) ||
      mpx_social_push_reaction(&r->social, &reaction))
    return "social-dedup";
  const MpxChatMessage *first = mpx_social_chat_at(&r->social, 0);
  const MpxReactionEvent *last = mpx_social_last_reaction(&r->social);
  char oldest[MPX_MSG_ID_MAX];
  snprintf(oldest, sizeof(oldest), "%u", r->messages > 1 ? r->messages - 1 : 1);
  size_t count = r->messages > 1 ? 2 : 1;
  if (mpx_social_chat_count(&r->social) != count ||
      r->social.reaction_count != count || !first ||
      strcmp(first->id, oldest) || !last || strcmp(last->id, reaction.id))
    return "bounded-social-order";
  if (r->messages > 2)
    r->label = SOCIAL_EVICTION;
  return NULL;
}

typedef enum Action {
  CLAIM,
  TOGGLE,
  ACK,
  BLACKHOLE,
  NUDGE,
  SEEK,
  SOCIAL,
  ACTION_COUNT
} Action;

static const char *const actions[ACTION_COUNT] = {
    [CLAIM] = "claim",         [TOGGLE] = "toggle", [ACK] = "ack",
    [BLACKHOLE] = "blackhole", [NUDGE] = "nudge",   [SEEK] = "seek",
    [SOCIAL] = "social"};

static Action read_action(MpxStrSlice request, uint64_t *peer) {
  MpxStrSlice action;
  char name[32];
  if (mpx_json_find_value(request, "action", &action) != MPX_OK ||
      mpx_json_find_str(action, "op", name, sizeof(name)) != MPX_OK ||
      mpx_json_find_u64(action, "peer", peer) != MPX_OK || *peer >= 2)
    return ACTION_COUNT;
  for (Action a = CLAIM; a < ACTION_COUNT; ++a)
    if (!strcmp(name, actions[a]))
      return a;
  return ACTION_COUNT;
}

/* At most one peer has outstanding claims. Its partner holds the room's
 * committed state until delivery. Removing steps during shrink can make
 * a delivery obsolete, in which case it has no effect. */
static const char *act(Room *r, Action op, size_t i) {
  MpxSyncState *p = &r->peers[i], *other = &r->peers[1 - i];
  r->label = NONE;
  if (op == SOCIAL)
    return social(r);
  if (op == CLAIM || op == TOGGLE) {
    if (other->authority == MPX_AUTH_CLAIMED)
      return NULL;
    MpxSyncEvent local = {.kind = MPX_SYNC_EVT_LOCAL_SEEK,
                          .position_ms = p->position_ms + 2500};
    if (op == TOGGLE) {
      local.kind =
          p->paused ? MPX_SYNC_EVT_LOCAL_PLAY : MPX_SYNC_EVT_LOCAL_PAUSE;
      local.position_ms = p->position_ms;
    }
    uint64_t command = p->command_id;
    MpxSyncOutcome out = mpx_sync_apply(p, &local);
    if (!out.accepted || out.command_id != command + 1 ||
        out.authority != MPX_AUTH_CLAIMED ||
        out.action != MPX_SYNC_ACTION_BROADCAST)
      return "local-claim-broadcast";
  } else if (op == ACK) {
    if (p->authority != MPX_AUTH_CLAIMED)
      return NULL;
    r->confirmed.command_id = p->command_id;
    r->confirmed.position_ms = p->position_ms;
    r->confirmed.paused = p->paused;
    strcpy(r->confirmed.from_device_id, p->local_device_id);
    if (mpx_sync_apply(p, &r->confirmed).status != MPX_ERR_SELF_ECHO ||
        !mpx_sync_apply(other, &r->confirmed).accepted)
      return "claim-confirmed-once";
    r->label = SELF_ECHO;
  } else if (op == BLACKHOLE) {
    return blackhole(r, i);
  } else if (op == NUDGE || op == SEEK) {
    if (p->authority == MPX_AUTH_CLAIMED || (p->paused && op == NUDGE))
      return NULL;
    bool soft = op == NUDGE;
    MpxSyncEvent event = r->confirmed;
    event.has_local_position = true;
    uint64_t delta = soft ? 200 : 500;
    event.local_position_ms =
        i ? event.position_ms + delta : event.position_ms - delta;
    MpxSyncOutcome out = mpx_sync_apply(p, &event);
    MpxSyncAction expected =
        soft ? MPX_SYNC_ACTION_SOFT_NUDGE : MPX_SYNC_ACTION_HARD_SEEK;
    int32_t nudge = i ? 985 : 1015;
    if (!out.accepted || out.action != expected ||
        out.rate_milli != (soft ? nudge : 1000))
      return "drift-correction";
    r->label = soft ? SOFT_NUDGE : HARD_SEEK;
  }
  return NULL;
}

static const char *check(const Room *r) {
  for (size_t i = 0; i < 2; ++i) {
    const MpxSyncState *p = &r->peers[i];
    if (p->authority == MPX_AUTH_CLAIMED) {
      if (p->command_id <= r->confirmed.command_id)
        return "claim-must-advance-command";
    } else if (!matches(p, &r->confirmed))
      return "confirmed-peers-converge";
  }
  return NULL;
}

/* Tear v4 single-host protocol. Only constant test strings are written to JSON.
 */
static void describe(FILE *out) {
  fputs(",\"result\":{\"tests\":[{\"id\":\"" TEST_ID "\",\"hosts\":[\"room\"],"
        "\"maxSteps\":96,\"bug\":\"" BUG "\",\"cover\":[",
        out);
  for (size_t i = 1; i < LABEL_COUNT; ++i)
    fprintf(out, "%s{\"label\":\"%s\",\"minPercent\":80}", i > 1 ? "," : "",
            labels[i]);
  fputs("]}]}", out);
}

/* Keep choice indices stable for shrinking, but prefer outstanding deliveries
 * and drift cases the trial has not reached yet. */
static int weight(const Room *r, size_t peer, Action action) {
  const MpxSyncState *p = &r->peers[peer];
  if (p->authority == MPX_AUTH_CLAIMED)
    return action == ACK || action == BLACKHOLE ? 5 : 1;
  if (action == NUDGE && !p->paused && !r->seen[SOFT_NUDGE])
    return 8;
  if (action == SEEK && !r->seen[HARD_SEEK])
    return 8;
  if (action == TOGGLE && p->paused)
    return 3;
  return 1;
}

static void choices(FILE *out, const Room *r) {
  fputs(",\"result\":{\"choices\":[", out);
  for (size_t i = 0; i < 2; ++i) {
    for (Action a = CLAIM; a < ACTION_COUNT; ++a) {
      fprintf(out, "%s{\"weight\":%d,\"action\":{\"op\":\"%s\",\"peer\":%zu}}",
              i || a ? "," : "", weight(r, i, a), actions[a], i);
    }
  }
  fputs("]}", out);
}

static bool dispatch(FILE *out, Room *room, MpxStrSlice request) {
  uint64_t id, version;
  char op[32];
  if (mpx_json_find_u64(request, "id", &id) != MPX_OK ||
      mpx_json_find_u64(request, "v", &version) != MPX_OK || version != 4 ||
      mpx_json_find_str(request, "op", op, sizeof(op)) != MPX_OK)
    return false;
  const char *failure = NULL, *protocol = NULL;
  fprintf(out, "{\"v\":4,\"id\":%" PRIu64, id);
  if (!strcmp(op, "describe")) {
    describe(out);
  } else if (!strcmp(op, "open")) {
    char bug[128];
    bool planted =
        mpx_json_find_str(request, "bug", bug, sizeof(bug)) == MPX_OK &&
        !strcmp(bug, BUG);
    open_room(room, planted);
  } else if (!strcmp(op, "choices")) {
    choices(out, room);
  } else if (!strcmp(op, "act")) {
    uint64_t peer;
    Action action = read_action(request, &peer);
    if (action == ACTION_COUNT) {
      protocol = "Expected a room action and peer 0 or 1";
    } else {
      failure = act(room, action, (size_t)peer);
      if (!failure)
        fputs(",\"result\":null", out);
    }
  } else if (!strcmp(op, "check")) {
    failure = check(room);
    if (!failure && room->label) {
      room->seen[room->label] = true;
      fprintf(out, ",\"labels\":[{\"tag\":\"%s\"}]", labels[room->label]);
    }
    room->label = NONE;
  } else if (!strcmp(op, "settle")) {
    fprintf(out,
            ",\"result\":{\"confirmed\":%" PRIu64 ",\"a\":%" PRIu64
            ",\"b\":%" PRIu64 ",\"messages\":%u}",
            room->confirmed.command_id, room->peers[0].command_id,
            room->peers[1].command_id, room->messages);
  } else if (strcmp(op, "reply") && strcmp(op, "close") && strcmp(op, "turn")) {
    protocol = "Unsupported Tear request";
  }
  if (protocol)
    fprintf(
        out,
        ",\"ok\":false,\"error\":{\"kind\":\"protocol\",\"message\":\"%s\"}",
        protocol);
  else if (failure)
    fprintf(out,
            ",\"ok\":false,\"error\":{\"kind\":\"assert\",\"message\":\"%s\","
            "\"failure\":{\"name\":\"%s\",\"message\":\"%s\"}}",
            failure, failure, failure);
  else
    fputs(",\"ok\":true", out);
  fputs(",\"idle\":true,\"out\":[],\"nextTimerNs\":null,\"timers\":{},"
        "\"events\":[],\"done\":[],\"nodes\":[],\"commands\":[],"
        "\"decisions\":{\"platform\":{\"decisions\":[]},\"runtime\":{"
        "\"decisions\":[]}}}\n",
        out);
  return fflush(out) == 0;
}

int main(void) {
  FILE *in = stdin, *out = stdout;
  const char *channel = getenv("TEAR_CHANNEL_FDS");
  if (channel) {
    int r, w;
    char extra;
    if (sscanf(channel, "%9d,%9d%c", &r, &w, &extra) != 2 || r < 0 || w < 0 ||
        r == w || !(in = fdopen(r, "r")) || !(out = fdopen(w, "w"))) {
      fputs("mpx_tear_host: invalid TEAR_CHANNEL_FDS\n", stderr);
      return 1;
    }
  }
  Room room = {0};
  static char line[1024 * 1024 + 2];
  while (fgets(line, sizeof(line), in)) {
    if (!strchr(line, '\n') ||
        !dispatch(out, &room, mpx_slice_from_cstr(line))) {
      fputs("mpx_tear_host: invalid Tear v4 request or channel error\n",
            stderr);
      return 1;
    }
  }
  return ferror(in) ? 1 : 0;
}
