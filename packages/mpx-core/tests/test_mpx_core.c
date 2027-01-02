#include "mpx_app.h"
#include "mpx_core.h"
#include "mpx_fb_render.h"
#include "mpx_font_atlas.h"
#include "mpx_hal.h"
#include "mpx_hls.h"
#include "mpx_http.h"
#include "mpx_loader.h"
#include "mpx_plex.h"
#include "mpx_jpeg.h"
#include "mpx_png.h"
#include "jpeg_420.h"
#include "../../tokens/generated/mpx_tokens.h"

#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * Minimal Self-Contained JSON Slice Reader (Test Harness Only)
 * ============================================================================ */

typedef struct JsonCursor {
  const char *p;
  const char *end;
} JsonCursor;

static void json_skip_ws(JsonCursor *c) {
  while (c->p < c->end && isspace((unsigned char)*c->p)) {
    c->p++;
  }
}

static bool json_expect_char(JsonCursor *c, char ch) {
  json_skip_ws(c);
  if (c->p >= c->end || *c->p != ch) {
    return false;
  }
  c->p++;
  return true;
}

static bool json_parse_string(JsonCursor *c, char *out, size_t out_cap) {
  json_skip_ws(c);
  if (c->p >= c->end || *c->p != '"') {
    return false;
  }
  c->p++;
  size_t len = 0;
  while (c->p < c->end && *c->p != '"') {
    char ch = *c->p++;
    if (ch == '\\' && c->p < c->end) {
      char esc = *c->p++;
      switch (esc) {
      case '"':
      case '\\':
      case '/':
        ch = esc;
        break;
      case 'n':
        ch = '\n';
        break;
      case 'r':
        ch = '\r';
        break;
      case 't':
        ch = '\t';
        break;
      default:
        ch = esc;
        break;
      }
    }
    if (out != NULL && len + 1 < out_cap) {
      out[len++] = ch;
    }
  }
  if (c->p >= c->end || *c->p != '"') {
    return false;
  }
  c->p++;
  if (out != NULL && out_cap > 0) {
    out[len] = '\0';
  }
  return true;
}

static bool json_parse_u64(JsonCursor *c, uint64_t *out) {
  json_skip_ws(c);
  if (c->p >= c->end || !isdigit((unsigned char)*c->p)) {
    return false;
  }
  uint64_t val = 0;
  while (c->p < c->end && isdigit((unsigned char)*c->p)) {
    val = val * 10u + (uint64_t)(*c->p - '0');
    c->p++;
  }
  *out = val;
  return true;
}

static bool json_parse_double(JsonCursor *c, double *out) {
  json_skip_ws(c);
  if (c->p >= c->end) {
    return false;
  }
  char *endptr = NULL;
  double val = strtod(c->p, &endptr);
  if (endptr == c->p) {
    return false;
  }
  c->p = endptr;
  *out = val;
  return true;
}

static bool json_parse_bool(JsonCursor *c, bool *out) {
  json_skip_ws(c);
  if ((size_t)(c->end - c->p) >= 4 && memcmp(c->p, "true", 4) == 0) {
    c->p += 4;
    *out = true;
    return true;
  }
  if ((size_t)(c->end - c->p) >= 5 && memcmp(c->p, "false", 5) == 0) {
    c->p += 5;
    *out = false;
    return true;
  }
  return false;
}

static bool json_skip_value(JsonCursor *c);

static bool json_skip_container(JsonCursor *c, char open_ch, char close_ch) {
  if (!json_expect_char(c, open_ch)) {
    return false;
  }
  json_skip_ws(c);
  if (c->p < c->end && *c->p == close_ch) {
    c->p++;
    return true;
  }
  for (;;) {
    if (open_ch == '{') {
      if (!json_parse_string(c, NULL, 0) || !json_expect_char(c, ':')) {
        return false;
      }
    }
    if (!json_skip_value(c)) {
      return false;
    }
    json_skip_ws(c);
    if (c->p < c->end && *c->p == ',') {
      c->p++;
      continue;
    }
    return json_expect_char(c, close_ch);
  }
}

static bool json_skip_value(JsonCursor *c) {
  json_skip_ws(c);
  if (c->p >= c->end) {
    return false;
  }
  if (*c->p == '{') {
    return json_skip_container(c, '{', '}');
  }
  if (*c->p == '[') {
    return json_skip_container(c, '[', ']');
  }
  if (*c->p == '"') {
    return json_parse_string(c, NULL, 0);
  }
  if (*c->p == 't' || *c->p == 'f') {
    bool b = false;
    return json_parse_bool(c, &b);
  }
  if ((size_t)(c->end - c->p) >= 4 && memcmp(c->p, "null", 4) == 0) {
    c->p += 4;
    return true;
  }
  double d = 0.0;
  return json_parse_double(c, &d);
}

static bool json_find_field(JsonCursor obj, const char *key,
                            JsonCursor *out_val) {
  if (!json_expect_char(&obj, '{')) {
    return false;
  }
  json_skip_ws(&obj);
  if (obj.p < obj.end && *obj.p == '}') {
    return false;
  }
  char field_name[128];
  for (;;) {
    if (!json_parse_string(&obj, field_name, sizeof(field_name)) ||
        !json_expect_char(&obj, ':')) {
      return false;
    }
    json_skip_ws(&obj);
    JsonCursor val_start = obj;
    if (!json_skip_value(&obj)) {
      return false;
    }
    if (strcmp(field_name, key) == 0) {
      out_val->p = val_start.p;
      out_val->end = obj.p;
      return true;
    }
    json_skip_ws(&obj);
    if (obj.p < obj.end && *obj.p == ',') {
      obj.p++;
      continue;
    }
    return false;
  }
}

static bool json_next_array_item(JsonCursor *arr, bool *first,
                                 JsonCursor *out_item) {
  if (*first) {
    if (!json_expect_char(arr, '[')) {
      return false;
    }
    json_skip_ws(arr);
    if (arr->p < arr->end && *arr->p == ']') {
      arr->p++;
      return false;
    }
    *first = false;
  } else {
    json_skip_ws(arr);
    if (arr->p >= arr->end || *arr->p == ']') {
      if (arr->p < arr->end) {
        arr->p++;
      }
      return false;
    }
    if (!json_expect_char(arr, ',')) {
      return false;
    }
  }
  json_skip_ws(arr);
  JsonCursor start = *arr;
  if (!json_skip_value(arr)) {
    return false;
  }
  out_item->p = start.p;
  out_item->end = arr->p;
  return true;
}

/* Whether the last json_next_array_item stopped at the array's end, and not at
 * something it could not read. */
static bool json_array_done(const JsonCursor *arr) { return arr->p[-1] == ']'; }

/* ============================================================================
 * Assertion Helper & Conformance Test Runners
 * ============================================================================ */

static int g_failures = 0;

#define EXPECT(cond, ...)                                                      \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "FAIL [%s:%d]: ", __FILE__, __LINE__);                   \
      fprintf(stderr, __VA_ARGS__);                                            \
      fprintf(stderr, "\n");                                                   \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

static bool read_file_all(const char *path, char **out_buf, size_t *out_len) {
  FILE *f = fopen(path, "rb");
  if (f == NULL) {
    return false;
  }
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return false;
  }
  long sz = ftell(f);
  if (sz < 0) {
    fclose(f);
    return false;
  }
  rewind(f);
  char *buf = (char *)malloc((size_t)sz + 1u);
  if (buf == NULL) {
    fclose(f);
    return false;
  }
  size_t nread = fread(buf, 1, (size_t)sz, f);
  fclose(f);
  buf[nread] = '\0';
  *out_buf = buf;
  *out_len = nread;
  return true;
}

static void run_syncplay_vectors(JsonCursor root) {
  JsonCursor drift_obj;
  EXPECT(json_find_field(root, "drift", &drift_obj), "missing drift config");

  MpxDriftConfig drift = mpx_drift_config_default();
  JsonCursor val;
  uint64_t uval = 0;
  double dval = 0.0;
  if (json_find_field(drift_obj, "softThresholdMs", &val) &&
      json_parse_u64(&val, &uval)) {
    drift.soft_threshold_ms = (uint32_t)uval;
  }
  if (json_find_field(drift_obj, "hardSeekThresholdMs", &val) &&
      json_parse_u64(&val, &uval)) {
    drift.hard_seek_threshold_ms = (uint32_t)uval;
  }
  if (json_find_field(drift_obj, "minRate", &val) &&
      json_parse_double(&val, &dval)) {
    drift.min_rate_milli = (int32_t)llround(dval * 1000.0);
  }
  if (json_find_field(drift_obj, "maxRate", &val) &&
      json_parse_double(&val, &dval)) {
    drift.max_rate_milli = (int32_t)llround(dval * 1000.0);
  }

  JsonCursor arr;
  EXPECT(json_find_field(root, "syncplayVectors", &arr),
         "missing syncplayVectors");

  bool first = true;
  JsonCursor item;
  size_t count = 0;
  while (json_next_array_item(&arr, &first, &item)) {
    count++;
    char vec_id[64] = {0};
    if (json_find_field(item, "id", &val)) {
      json_parse_string(&val, vec_id, sizeof(vec_id));
    }

    JsonCursor init_obj, evt_obj, exp_obj;
    EXPECT(json_find_field(item, "initial", &init_obj), "%s missing initial",
           vec_id);
    EXPECT(json_find_field(item, "event", &evt_obj), "%s missing event",
           vec_id);
    EXPECT(json_find_field(item, "expect", &exp_obj), "%s missing expect",
           vec_id);

    char local_dev[MPX_DEVICE_ID_MAX] = {0};
    char auth_str[32] = "confirmed";
    uint64_t init_cmd = 0, init_pos = 0, init_ts = 0;
    bool init_paused = false;

    EXPECT(json_find_field(init_obj, "localDeviceId", &val) &&
               json_parse_string(&val, local_dev, sizeof(local_dev)),
           "%s localDeviceId", vec_id);
    EXPECT(json_find_field(init_obj, "commandId", &val) &&
               json_parse_u64(&val, &init_cmd),
           "%s commandId", vec_id);
    if (json_find_field(init_obj, "authority", &val)) {
      EXPECT(json_parse_string(&val, auth_str, sizeof(auth_str)),
             "%s authority", vec_id);
    }
    EXPECT(json_find_field(init_obj, "paused", &val) &&
               json_parse_bool(&val, &init_paused),
           "%s paused", vec_id);
    EXPECT(json_find_field(init_obj, "positionMs", &val) &&
               json_parse_u64(&val, &init_pos),
           "%s positionMs", vec_id);
    EXPECT(json_find_field(init_obj, "lastUpdateMs", &val) &&
               json_parse_u64(&val, &init_ts),
           "%s lastUpdateMs", vec_id);

    MpxSyncState state;
    EXPECT(mpx_sync_init(&state, local_dev, init_cmd, init_paused, init_pos,
                         init_ts, drift) == MPX_OK,
           "%s sync_init", vec_id);
    if (json_find_field(init_obj, "playbackRate", &val)) {
      EXPECT(json_parse_double(&val, &state.playback_rate),
             "%s initial.playbackRate", vec_id);
      state.rate_milli = (int32_t)llround(state.playback_rate * 1000.0);
    }
    if (strcmp(auth_str, "claimed") == 0) {
      mpx_sync_set_authority(&state, MPX_AUTH_CLAIMED);
    } else {
      mpx_sync_set_authority(&state, MPX_AUTH_CONFIRMED);
    }

    MpxSyncEvent evt;
    memset(&evt, 0, sizeof(evt));
    char kind_str[32] = {0};
    EXPECT(json_find_field(evt_obj, "kind", &val) &&
               json_parse_string(&val, kind_str, sizeof(kind_str)),
           "%s event.kind", vec_id);
    EXPECT(json_find_field(evt_obj, "nowMs", &val) &&
               json_parse_u64(&val, &evt.now_ms),
           "%s event.nowMs", vec_id);
    EXPECT(json_find_field(evt_obj, "positionMs", &val) &&
               json_parse_u64(&val, &evt.position_ms),
           "%s event.positionMs", vec_id);

    if (strcmp(kind_str, "remote_state") == 0) {
      evt.kind = MPX_SYNC_EVT_REMOTE_STATE;
      EXPECT(json_find_field(evt_obj, "fromDeviceId", &val) &&
                 json_parse_string(&val, evt.from_device_id,
                                   sizeof(evt.from_device_id)),
             "%s event.fromDeviceId", vec_id);
      EXPECT(json_find_field(evt_obj, "commandId", &val) &&
                 json_parse_u64(&val, &evt.command_id),
             "%s event.commandId", vec_id);
      EXPECT(json_find_field(evt_obj, "paused", &val) &&
                 json_parse_bool(&val, &evt.paused),
             "%s event.paused", vec_id);
      if (json_find_field(evt_obj, "localPositionMs", &val)) {
        evt.has_local_position = true;
        EXPECT(json_parse_u64(&val, &evt.local_position_ms),
               "%s event.localPositionMs", vec_id);
      }
    } else if (strcmp(kind_str, "local_seek") == 0) {
      evt.kind = MPX_SYNC_EVT_LOCAL_SEEK;
    } else if (strcmp(kind_str, "local_pause") == 0) {
      evt.kind = MPX_SYNC_EVT_LOCAL_PAUSE;
    } else if (strcmp(kind_str, "local_play") == 0) {
      evt.kind = MPX_SYNC_EVT_LOCAL_PLAY;
    } else {
      EXPECT(false, "%s unknown event kind: %s", vec_id, kind_str);
    }

    MpxSyncOutcome out = mpx_sync_apply(&state, &evt);

    bool exp_accepted = false, exp_paused = false;
    uint64_t exp_cmd = 0, exp_pos = 0;
    double exp_rate = 1.0;
    char exp_action[32] = {0};
    EXPECT(json_find_field(exp_obj, "accepted", &val) &&
               json_parse_bool(&val, &exp_accepted),
           "%s expect.accepted", vec_id);
    EXPECT(json_find_field(exp_obj, "commandId", &val) &&
               json_parse_u64(&val, &exp_cmd),
           "%s expect.commandId", vec_id);
    EXPECT(json_find_field(exp_obj, "paused", &val) &&
               json_parse_bool(&val, &exp_paused),
           "%s expect.paused", vec_id);
    EXPECT(json_find_field(exp_obj, "positionMs", &val) &&
               json_parse_u64(&val, &exp_pos),
           "%s expect.positionMs", vec_id);
    EXPECT(json_find_field(exp_obj, "action", &val) &&
               json_parse_string(&val, exp_action, sizeof(exp_action)),
           "%s expect.action", vec_id);
    EXPECT(json_find_field(exp_obj, "playbackRate", &val) &&
               json_parse_double(&val, &exp_rate),
           "%s expect.playbackRate", vec_id);

    EXPECT(out.accepted == exp_accepted, "%s accepted mismatch", vec_id);
    EXPECT(out.command_id == exp_cmd, "%s commandId mismatch", vec_id);
    EXPECT(out.paused == exp_paused, "%s paused mismatch", vec_id);
    EXPECT(out.position_ms == exp_pos, "%s positionMs mismatch", vec_id);
    EXPECT(strcmp(mpx_sync_action_name(out.action), exp_action) == 0,
           "%s action mismatch: got %s expected %s", vec_id,
           mpx_sync_action_name(out.action), exp_action);
    EXPECT(fabs(out.playback_rate - exp_rate) < 1e-9,
           "%s playbackRate mismatch: got %.6f expected %.6f", vec_id,
           out.playback_rate, exp_rate);

    if (strcmp(vec_id, "sync-03-self-echo-suppressed") == 0) {
      EXPECT(state.authority == MPX_AUTH_CONFIRMED,
             "self-echo must confirm authority");
    }
    if (strcmp(vec_id, "sync-06-local-seek-increments-counter") == 0) {
      EXPECT(state.authority == MPX_AUTH_CLAIMED,
             "local seek must mark authority claimed");
    }
  }
  EXPECT(count > 0u && json_array_done(&arr), "syncplayVectors stopped at %zu",
         count);

  /* Local nudges do not change the shared room timeline. */
  MpxSyncState rate_st;
  EXPECT(mpx_sync_init(&rate_st, "dev-a", 1u, false, 10000u, 1000u, drift) ==
             MPX_OK,
         "rate projection init");
  rate_st.playback_rate = 1.015;
  EXPECT(mpx_sync_projected_position_ms(&rate_st, 3000u) == 12000u,
         "room projection must advance at 1x (10000 + 2000)");

  printf("  [PASS] syncplayVectors (%zu vectors + rate projection)\n", count);
}

static void run_leader_vectors(JsonCursor root) {
  JsonCursor arr;
  EXPECT(json_find_field(root, "leaderElectionVectors", &arr),
         "missing leaderElectionVectors");

  bool first = true;
  JsonCursor item;
  size_t count = 0;
  while (json_next_array_item(&arr, &first, &item)) {
    count++;
    char vec_id[64] = {0};
    JsonCursor val;
    if (json_find_field(item, "id", &val)) {
      json_parse_string(&val, vec_id, sizeof(vec_id));
    }

    JsonCursor parts_arr, exp_arr;
    EXPECT(json_find_field(item, "participants", &parts_arr),
           "%s missing participants", vec_id);
    EXPECT(json_find_field(item, "expectOrder", &exp_arr),
           "%s missing expectOrder", vec_id);

    MpxParticipant participants[MPX_MAX_PARTICIPANTS];
    size_t pcount = 0;
    bool pfirst = true;
    JsonCursor pitem;
    while (json_next_array_item(&parts_arr, &pfirst, &pitem)) {
      EXPECT(pcount < MPX_MAX_PARTICIPANTS, "too many participants");
      MpxParticipant *p = &participants[pcount++];
      memset(p, 0, sizeof(*p));
      EXPECT(json_find_field(pitem, "plexUserId", &val) &&
                 json_parse_u64(&val, &p->plex_user_id),
             "%s plexUserId", vec_id);
      EXPECT(json_find_field(pitem, "deviceId", &val) &&
                 json_parse_string(&val, p->device_id, sizeof(p->device_id)),
             "%s deviceId", vec_id);
      EXPECT(json_find_field(pitem, "canCreateRoom", &val) &&
                 json_parse_bool(&val, &p->can_create_room),
             "%s canCreateRoom", vec_id);
      EXPECT(json_find_field(pitem, "isPresent", &val) &&
                 json_parse_bool(&val, &p->is_present),
             "%s isPresent", vec_id);
    }

    size_t order[MPX_MAX_PARTICIPANTS];
    size_t elected =
        mpx_elect_leaders(participants, pcount, order, MPX_MAX_PARTICIPANTS);

    size_t exp_idx = 0;
    bool efirst = true;
    JsonCursor eitem;
    while (json_next_array_item(&exp_arr, &efirst, &eitem)) {
      char exp_dev[MPX_DEVICE_ID_MAX] = {0};
      EXPECT(json_parse_string(&eitem, exp_dev, sizeof(exp_dev)),
             "%s expectOrder[%zu]", vec_id, exp_idx);
      EXPECT(exp_idx < elected, "%s fewer elected than expected", vec_id);
      if (exp_idx < elected) {
        EXPECT(strcmp(participants[order[exp_idx]].device_id, exp_dev) == 0,
               "%s order[%zu]: got %s expected %s", vec_id, exp_idx,
               participants[order[exp_idx]].device_id, exp_dev);
      }
      exp_idx++;
    }
    EXPECT(elected == exp_idx, "%s elected count mismatch: got %zu expected %zu",
           vec_id, elected, exp_idx);
  }
  EXPECT(count > 0u && json_array_done(&arr), "leader vectors stopped at %zu",
         count);
  EXPECT(mpx_leader_failover_delay_ms(0, 8000u) == 0u, "rank 0 delay");
  EXPECT(mpx_leader_failover_delay_ms(1, 8000u) == 8000u, "rank 1 delay");
  EXPECT(mpx_leader_failover_delay_ms(2, 8000u) == 16000u, "rank 2 delay");

  /* Top-K regression: higher-priority candidates later in array must NOT be dropped */
  MpxParticipant topk_parts[5] = {
      {500u, "obs-1", false, true},
      {400u, "obs-2", false, true},
      {300u, "host-late-2", true, true},
      {100u, "host-late-offline", true, false},
      {50u, "host-last-best", true, true},
  };
  size_t top2[2] = {0, 0};
  size_t n_top2 = mpx_elect_leaders(topk_parts, 5u, top2, 2u);
  EXPECT(n_top2 == 2u, "top-2 leader count");
  EXPECT(strcmp(topk_parts[top2[0]].device_id, "host-last-best") == 0,
         "top-2 rank 0 must find last high-priority participant");
  EXPECT(strcmp(topk_parts[top2[1]].device_id, "host-late-2") == 0,
         "top-2 rank 1 must find second high-priority participant");

  printf("  [PASS] leaderElectionVectors (%zu vectors + top-K scan)\n", count);
}

static void run_drawlist_and_layout_tests(void) {
  /* Verify compiled DTCG Multiplex tokens are wired directly into palette & tiers */
  MpxMultiplexPalette pal = mpx_multiplex_palette();
  EXPECT(pal.bg_canvas == MPX_COLOR_CANVAS_RGBA8, "canvas token match");
  EXPECT(pal.surface_card == MPX_COLOR_SURFACE2_RGBA8, "surface2 token match");
  EXPECT(pal.surface_elevated == MPX_COLOR_SURFACE3_RGBA8,
         "surface3 token match");
  EXPECT(pal.text_primary == MPX_COLOR_TEXT_PRIMARY_RGBA8,
         "text_primary token match");
  EXPECT(pal.text_muted == MPX_COLOR_TEXT_SECONDARY_RGBA8,
         "text_secondary token match");
  EXPECT(pal.accent_focus == MPX_FOCUS_OUTLINE_RGBA8, "focus accent match");

  MpxLayoutMetrics t2 = mpx_layout_for_tier(MPX_TIER_2);
  EXPECT(t2.viewport.w == (int16_t)mpx_tier2_caps.logical.w &&
             t2.viewport.h == (int16_t)mpx_tier2_caps.logical.h,
         "Tier 2 viewport from mpx_tokens.h");
  EXPECT(t2.safe_rect.x == (int16_t)mpx_tier2_caps.safe.x &&
             t2.safe_rect.y == (int16_t)mpx_tier2_caps.safe.y &&
             t2.safe_rect.w == (int16_t)mpx_tier2_caps.safe.w &&
             t2.safe_rect.h == (int16_t)mpx_tier2_caps.safe.h,
         "Tier 2 5%% title-safe rect from mpx_tokens.h");
  EXPECT(t2.poster_w == (int16_t)mpx_tier2_caps.poster_w &&
             t2.poster_h == (int16_t)mpx_tier2_caps.poster_h &&
             t2.poster_gap == (int16_t)mpx_tier2_caps.poster_gap,
         "Tier 2 poster dims from mpx_tokens.h");
  EXPECT(t2.min_stroke_px == mpx_tier2_caps.min_stroke_px,
         "Tier 2 min stroke from mpx_tokens.h");

  MpxLayoutMetrics t3 = mpx_layout_for_tier(MPX_TIER_3);
  EXPECT(t3.viewport.w == (int16_t)mpx_tier3_caps.logical.w &&
             t3.viewport.h == (int16_t)mpx_tier3_caps.logical.h,
         "Tier 3 viewport from mpx_tokens.h");
  EXPECT(t3.safe_rect.x == (int16_t)mpx_tier3_caps.safe.x &&
             t3.safe_rect.y == (int16_t)mpx_tier3_caps.safe.y &&
             t3.safe_rect.w == (int16_t)mpx_tier3_caps.safe.w &&
             t3.safe_rect.h == (int16_t)mpx_tier3_caps.safe.h,
         "Tier 3 5%% title-safe rect from mpx_tokens.h");
  EXPECT(t3.poster_w == (int16_t)mpx_tier3_caps.poster_w &&
             t3.poster_h == (int16_t)mpx_tier3_caps.poster_h &&
             t3.poster_gap == (int16_t)mpx_tier3_caps.poster_gap,
         "Tier 3 poster dims from mpx_tokens.h");

  MpxLayoutMetrics t4 = mpx_layout_for_tier(MPX_TIER_4);
  EXPECT(t4.viewport.w == (int16_t)mpx_tier4_caps.logical.w &&
             t4.viewport.h == (int16_t)mpx_tier4_caps.logical.h,
         "Tier 4 viewport from mpx_tokens.h");
  EXPECT(t4.safe_rect.x == 32 && t4.safe_rect.y == 24 &&
             t4.safe_rect.w == 576 && t4.safe_rect.h == 432,
         "Tier 4 5%% CRT action-safe rect 576x432 at (32,24)");
  EXPECT(t4.safe_rect.x >= (int16_t)mpx_tier4_caps.safe.x &&
             t4.safe_rect.y >= (int16_t)mpx_tier4_caps.safe.y &&
             t4.safe_rect.x + t4.safe_rect.w <=
                 (int16_t)(mpx_tier4_caps.safe.x + mpx_tier4_caps.safe.w) &&
             t4.safe_rect.y + t4.safe_rect.h <=
                 (int16_t)(mpx_tier4_caps.safe.y + mpx_tier4_caps.safe.h) &&
             t4.safe_rect.x * 2 + t4.safe_rect.w == t4.viewport.w &&
             t4.safe_rect.y * 2 + t4.safe_rect.h == t4.viewport.h,
         "Tier 4 action-safe rect centered inside token title-safe rect");
  EXPECT(t4.poster_w == (int16_t)mpx_tier4_caps.poster_w &&
             t4.poster_h == (int16_t)mpx_tier4_caps.poster_h &&
             t4.poster_gap == (int16_t)mpx_tier4_caps.poster_gap,
         "Tier 4 poster dims from mpx_tokens.h");
  EXPECT(t4.min_stroke_px == mpx_tier4_caps.min_stroke_px &&
             t4.min_stroke_px >= 2u,
         "Tier 4 min stroke >= 2px");
  EXPECT(t4.even_scanlines, "Tier 4 even scanlines enabled");

  /* 256-entry DTCG mpx_ease_sample LUT and Q16.16 wrapper monotonicity */
  EXPECT(mpx_ease_sample(0u) == 0u, "lut ease(0) == 0");
  EXPECT(mpx_ease_sample(MPX_EASE_ONE) == MPX_EASE_ONE,
         "lut ease(65535) == 65535");
  EXPECT(mpx_ease_out_cubic_q16(0) == 0, "ease(0) == 0");
  EXPECT(mpx_ease_out_cubic_q16(MPX_Q16_ONE) == MPX_Q16_ONE, "ease(1) == 1");
  mpx_q16_t prev = 0;
  uint16_t prev_lut = 0u;
  for (int32_t step = 0; step <= 16; ++step) {
    uint16_t t16 = (uint16_t)(((uint32_t)step * (uint32_t)MPX_EASE_ONE) / 16u);
    uint16_t cur_lut = mpx_ease_sample(t16);
    EXPECT(cur_lut >= prev_lut, "mpx_ease_sample monotonic");
    prev_lut = cur_lut;

    mpx_q16_t cur = mpx_ease_out_cubic_q16((step * MPX_Q16_ONE) / 16);
    EXPECT(cur >= prev, "ease monotonic");
    prev = cur;
  }

  static MpxDrawList list;
  const MpxTier tiers[3] = {MPX_TIER_4, MPX_TIER_3, MPX_TIER_2};
  size_t total_cmds_validated = 0;
  for (size_t ti = 0; ti < 3; ++ti) {
    EXPECT(mpx_drawlist_reset(&list, tiers[ti]) == MPX_OK, "reset drawlist");

    /* Deliberately request a 1px stroke & overscanned rect; engine MUST clamp/promote */
    MpxRect overscan = {0, 0, 700, 500};
    EXPECT(mpx_draw_fill_rect(&list, overscan, MPX_COLOR_CANVAS_RGBA8,
                              MPX_FOCUS_OUTLINE_RGBA8, 1u, 25u) == MPX_OK,
           "overscan clamped draw");

    /* Exercise hardware depth primitives: gradient quad + feathered shadow */
    MpxRect grad_r = {40, 40, 200, 80};
    EXPECT(mpx_draw_gradient_quad(&list, grad_r, MPX_COLOR_CANVAS_RGBA8,
                                  MPX_COLOR_CANVAS_RGBA8,
                                  MPX_COLOR_SURFACE2_RGBA8,
                                  MPX_COLOR_SURFACE2_RGBA8, 8u,
                                  MPX_CORNER_ALL, MPX_DRAW_FLAG_NONE,
                                  26u) == MPX_OK,
           "gradient quad draw");
    EXPECT(mpx_draw_shadow_rect(&list, grad_r, MPX_COLOR_CANVAS_RGBA8, 8u, 8u,
                                0, 2, 25u) == MPX_OK,
           "shadow rect draw");

    EXPECT(mpx_drawlist_validate_safe_area(&list) == MPX_OK,
           "drawlist safe area / stroke / even scanline validation");

    /* Explicitly assert every UI command in Tier 4 is strictly inside the 576x432 action-safe rect */
    if (tiers[ti] == MPX_TIER_4) {
      for (size_t ci = 0; ci < list.cmd_count; ++ci) {
        const MpxDrawCmd *c = &list.cmds[ci];
        if (c->type == (uint8_t)MPX_DRAW_CLIP_POP) {
          continue;
        }
        if ((c->flags & MPX_DRAW_FLAG_FULL_BLEED) != 0u) {
          EXPECT(c->type == (uint8_t)MPX_DRAW_TEXTURE_QUAD ||
                     c->type == (uint8_t)MPX_DRAW_GRADIENT_QUAD ||
                     c->type == (uint8_t)MPX_DRAW_VIDEO_PLANE,
                 "Tier 4 full-bleed only allowed on video, backdrop or scrim");
          EXPECT(c->rect.x >= 0 && c->rect.y >= 0 &&
                     (c->rect.x + c->rect.w) <= (int16_t)MPX_TIER4_LOGICAL_W &&
                     (c->rect.y + c->rect.h) <= (int16_t)MPX_TIER4_LOGICAL_H,
                 "Tier 4 full-bleed cmd %zu out of 640x480 viewport", ci);
        } else {
          EXPECT(c->rect.x >= (int16_t)MPX_TIER4_ACTION_SAFE_X &&
                     c->rect.y >= (int16_t)MPX_TIER4_ACTION_SAFE_Y &&
                     (c->rect.x + c->rect.w) <=
                         (int16_t)(MPX_TIER4_ACTION_SAFE_X +
                                   MPX_TIER4_ACTION_SAFE_W) &&
                     (c->rect.y + c->rect.h) <=
                         (int16_t)(MPX_TIER4_ACTION_SAFE_Y +
                                   MPX_TIER4_ACTION_SAFE_H),
                 "Tier 4 cmd %zu out of 576x432 action-safe rect: (%d,%d,%d,%d)", ci,
                 c->rect.x, c->rect.y, c->rect.w, c->rect.h);
        }
        if (c->stroke_px > 0u) {
          EXPECT(c->stroke_px >= MPX_TIER4_MIN_STROKE_PX,
                 "Tier 4 cmd %zu stroke < 2px", ci);
        }
        EXPECT((c->rect.y & 1) == 0 && (c->rect.h & 1) == 0,
               "Tier 4 cmd %zu not on even scanline", ci);
      }
    }
    total_cmds_validated += list.cmd_count;
  }

  printf("  [PASS] drawlist x 3 tiers (%zu cmds "
         "validated)\n",
         total_cmds_validated);
}

static void run_perf_json_test(void) {
  MpxPerfFrame perf;
  memset(&perf, 0, sizeof(perf));
  snprintf(perf.platform, sizeof(perf.platform), "%s", "gamecube");
  perf.tier = MPX_TIER_4;
  perf.frame_index = 420u;
  perf.timestamp_ms = 7000u;
  perf.fps_milli = 59940u;
  perf.frame_time_us = 16683u;
  perf.draw_cmd_count = 64u;
  perf.mem_used_bytes = sizeof(MpxDrawList) + sizeof(MpxSyncState);
  perf.mem_budget_bytes = 24u * 1024u * 1024u;
  perf.drift_ms = -8;
  perf.buffer_health_ms = 5200u;
  perf.dropped_frames = 0u;
  perf.active_media_kind = MPX_MEDIA_LIVE_TV;

  char line[512];
  size_t written = 0;
  EXPECT(mpx_perf_format_json(&perf, line, sizeof(line), &written) == MPX_OK,
         "mpx_perf_format_json");
  EXPECT(strncmp(line, "MPX_PERF {", 10) == 0, "MPX_PERF prefix");
  EXPECT(strchr(line, '\n') == NULL, "single-line JSON");
  EXPECT(strstr(line, "\"platform\":\"gamecube\"") != NULL, "platform key");
  EXPECT(strstr(line, "\"activeMediaKind\":\"live_tv\"") != NULL,
         "media kind key");
  EXPECT(written == strlen(line), "written length");
  printf("  [PASS] MPX_PERF JSON (%zu bytes): %s\n", written, line);
}

static void run_http_and_extractors_tests(void) {
  /* 1. Streaming Content-Length response fed 1 byte at a time */
  const char *raw_cl =
      "HTTP/1.1 200 OK\r\n"
      "Content-Type: application/json\r\n"
      "Content-Length: 43\r\n"
      "ETag: \"abc123\"\r\n"
      "\r\n"
      "{\"id\":9012,\"code\":\"K7M4\",\"authToken\":\"tok\"}";
  MpxHttpParser p;
  EXPECT(mpx_http_parser_init(&p) == MPX_OK, "http init");
  uint8_t body[128];
  size_t body_len = 0u;
  size_t raw_len = strlen(raw_cl);
  for (size_t i = 0u; i < raw_len; ++i) {
    size_t c = 0u, w = 0u;
    MpxStatus st = mpx_http_parser_feed(&p, (const uint8_t *)(raw_cl + i), 1u,
                                        &c, body + body_len,
                                        sizeof(body) - body_len, &w);
    EXPECT(st == MPX_OK && c == 1u, "byte feed ok at %zu", i);
    body_len += w;
  }
  EXPECT(mpx_http_parser_is_complete(&p), "cl complete");
  EXPECT(p.status_code == 200u, "status 200");
  EXPECT(strcmp(p.content_type, "application/json") == 0, "content type");
  EXPECT(body_len == 43u, "body len 43");
  body[body_len] = '\0';

  /* Plex JSON extractor checks */
  MpxStrSlice js = {(const char *)body, body_len};
  uint64_t pin_id = 0u;
  char pin_code[16] = {0};
  char token[32] = {0};
  EXPECT(mpx_json_find_u64(js, "id", &pin_id) == MPX_OK && pin_id == 9012u,
         "json pin id");
  EXPECT(mpx_json_find_str(js, "code", pin_code, sizeof(pin_code)) == MPX_OK &&
             strcmp(pin_code, "K7M4") == 0,
         "json pin code");
  EXPECT(mpx_json_find_str(js, "authToken", token, sizeof(token)) == MPX_OK &&
             strcmp(token, "tok") == 0,
         "json authToken");

  /* An interim answer comes before the real one, and a long header nobody
   * reads must not fail the response. */
  {
    char raw[900];
    int n = snprintf(raw, sizeof(raw),
                     "HTTP/1.1 103 Early Hints\r\nContent-Length: 9\r\n\r\n"
                     "HTTP/1.1 200 OK\r\nLocation: https://x/%0600d\r\n"
                     "Content-Length: 2\r\n\r\nhi",
                     1);
    size_t used = 0u, got = 0u;
    EXPECT(mpx_http_parser_init(&p) == MPX_OK, "interim init");
    EXPECT(mpx_http_parser_feed(&p, (const uint8_t *)raw, (size_t)n, &used,
                                body, sizeof(body), &got) == MPX_OK &&
               mpx_http_parser_is_complete(&p) && p.status_code == 200u &&
               used == (size_t)n && got == 2u && !memcmp(body, "hi", 2),
           "read the final response after 103 (status=%u body=%zu)",
           p.status_code, got);
  }

  /* 2. Transfer-Encoding: chunked with extension + trailer */
  const char *raw_chunked =
      "HTTP/1.1 200 OK\r\n"
      "Transfer-Encoding: chunked\r\n"
      "\r\n"
      "5;ext=1\r\n"
      "Hello\r\n"
      "A\r\n"
      " Multiplex\r\n"
      "0\r\n"
      "X-Trailer: ok\r\n"
      "\r\n";
  EXPECT(mpx_http_parser_init(&p) == MPX_OK, "http chunked init");
  body_len = 0u;
  for (size_t i = 0u; i < strlen(raw_chunked); ++i) {
    size_t c = 0u, w = 0u;
    EXPECT(mpx_http_parser_feed(&p, (const uint8_t *)(raw_chunked + i), 1u, &c,
                                body + body_len, sizeof(body) - body_len,
                                &w) == MPX_OK,
           "chunked byte feed");
    body_len += w;
  }
  EXPECT(mpx_http_parser_is_complete(&p) && p.chunked, "chunked complete");
  body[body_len] = '\0';
  EXPECT(strcmp((const char *)body, "Hello Multiplex") == 0,
         "chunked decoded body");

  /* 3. Plex XML tag + attribute extractor with entities, comments & CDATA */
  const char *plex_xml =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
      "<!-- comment with > and <Video ratingKey=\"999\" title=\"FAKE\"/> -->"
      "<MediaContainer size=\"2\">"
      "<![CDATA[ raw > text <Video ratingKey=\"998\" title=\"CDATA_FAKE\"/> ]]>"
      "<Video ratingKey=\"404\" title=\"Solaris &amp; Drift\" duration=\"7680000\"/>"
      "<Video ratingKey=\"405\" title=\"Night &quot;Shift&quot;\" duration=\"1680000\"/>"
      "</MediaContainer>";
  MpxStrSlice cur = mpx_slice_from_cstr(plex_xml);
  MpxStrSlice attrs;
  char title[64];
  uint64_t rkey = 0u;
  EXPECT(mpx_xml_next_tag(&cur, "Video", &attrs) == MPX_OK, "xml video 1");
  {
    /* Plex writes an apostrophe as &#39; in /api/users. A name cut to fit
     * never ends inside a character. */
    MpxStrSlice names = mpx_slice_from_cstr(
        "<User title=\"Bo&#39;s &#x26; &#x1F384;\" bad=\"&#0;&#xZ;&#99999999;\"/>");
    MpxStrSlice user;
    char name[32];
    EXPECT(mpx_xml_next_tag(&names, "User", &user) == MPX_OK, "user tag");
    EXPECT(mpx_xml_find_attr(user, "title", name, sizeof(name)) == MPX_OK &&
               !strcmp(name, "Bo's & \xF0\x9F\x8E\x84"),
           "decode numeric references (%s)", name);
    EXPECT(mpx_xml_find_attr(user, "title", name, 10u) == MPX_OK &&
               !strcmp(name, "Bo's & "),
           "never cut a character in half (%s)", name);
    EXPECT(mpx_xml_find_attr(user, "bad", name, sizeof(name)) == MPX_OK &&
               !strcmp(name, "&#0;&#xZ;&#99999999;"),
           "keep a reference that names no character (%s)", name);
  }
  EXPECT(mpx_xml_find_attr_u64(attrs, "ratingKey", &rkey) == MPX_OK &&
             rkey == 404u,
         "xml ratingKey 1 (skipped comment & CDATA fakes)");
  EXPECT(mpx_xml_find_attr(attrs, "title", title, sizeof(title)) == MPX_OK &&
             strcmp(title, "Solaris & Drift") == 0,
         "xml entity &amp;");
  EXPECT(mpx_xml_next_tag(&cur, "Video", &attrs) == MPX_OK, "xml video 2");
  EXPECT(mpx_xml_find_attr(attrs, "title", title, sizeof(title)) == MPX_OK &&
             strcmp(title, "Night \"Shift\"") == 0,
         "xml entity &quot;");
  EXPECT(mpx_xml_next_tag(&cur, "Video", &attrs) == MPX_ERR_NOT_FOUND,
         "xml eof");

  /* 4. Long ignored HTTP headers (>512 bytes) skipped cleanly; oversized status returns MPX_ERR_CAPACITY */
  char long_resp[2048];
  char csp_val[800];
  memset(csp_val, 'a', sizeof(csp_val) - 1u);
  csp_val[sizeof(csp_val) - 1u] = '\0';
  const char *esc_body = "{\"url\":\"https://a\\u0026b\\u003dc\"}";
  size_t esc_body_len = strlen(esc_body);
  int lr_n = snprintf(long_resp, sizeof(long_resp),
                      "HTTP/1.1 200 OK\r\n"
                      "Set-Cookie: sid=%s; Path=/\r\n"
                      "Content-Security-Policy: default-src 'self' %s\r\n"
                      "Content-Length: %zu\r\n"
                      "\r\n"
                      "%s",
                      csp_val, csp_val, esc_body_len, esc_body);
  EXPECT(lr_n > 1600 && (size_t)lr_n < sizeof(long_resp), "build long header resp");
  EXPECT(mpx_http_parser_init(&p) == MPX_OK, "long header init");
  size_t c_all = 0u, w_all = 0u;
  EXPECT(mpx_http_parser_feed(&p, (const uint8_t *)long_resp, (size_t)lr_n,
                              &c_all, body, sizeof(body), &w_all) == MPX_OK,
         "long ignored headers must not abort");
  EXPECT(mpx_http_parser_is_complete(&p) && w_all == esc_body_len,
         "long header body ok");
  body[w_all] = '\0';
  char decoded_url[64] = {0};
  EXPECT(mpx_json_find_str(mpx_slice_from_cstr((const char *)body), "url",
                           decoded_url, sizeof(decoded_url)) == MPX_OK &&
             strcmp(decoded_url, "https://a&b=c") == 0,
         "json \\u0026 and \\u003d decoded");

  /* Oversized status line must return MPX_ERR_CAPACITY (not masked as MPX_ERR_PARSE) */
  char huge_status[700];
  memset(huge_status, 'X', sizeof(huge_status) - 3u);
  memcpy(huge_status, "HTTP/1.1 200 ", 13u);
  huge_status[sizeof(huge_status) - 3u] = '\r';
  huge_status[sizeof(huge_status) - 2u] = '\n';
  huge_status[sizeof(huge_status) - 1u] = '\0';
  EXPECT(mpx_http_parser_init(&p) == MPX_OK, "huge status init");
  EXPECT(mpx_http_parser_feed(&p, (const uint8_t *)huge_status,
                              strlen(huge_status), &c_all, body, sizeof(body),
                              &w_all) == MPX_ERR_CAPACITY,
         "oversized status line must return MPX_ERR_CAPACITY");

  printf("  [PASS] mpx_http (streaming HTTP/1.1 + long headers + \\u00XX + XML CDATA/comments)\n");
}

static void run_hls_tests(void) {
  /* Verify 360+ byte *.plex.direct transcode URL fits MPX_HLS_URI_MAX (512) */
  char start_url[MPX_HLS_URI_MAX];
  const char *plex_direct_host =
      "https://192-168-1-42.abcdef0123456789abcdef0123456789.plex.direct:32400";
  EXPECT(mpx_hls_build_plex_start_url(
             plex_direct_host, "40412345",
             "mpx-session-gamecube-0123456789abcdef0123456789",
             "PlexToken0123456789abcdef0123456789", 4000u, 640u, 480u,
             start_url, sizeof(start_url)) == MPX_OK,
         "build 300+ byte plex.direct start url");
  EXPECT(strlen(start_url) > 256u && strlen(start_url) < MPX_HLS_URI_MAX,
         "plex.direct start url exceeds old 256 limit and fits 512");
  EXPECT(mpx_hls_validate_plex_url(start_url) == MPX_OK,
         "validate waitForSegments=1");
  EXPECT(mpx_hls_validate_plex_url(
             "https://pms.local:32400/video/:/transcode/universal/start.m3u8?protocol=hls") ==
             MPX_ERR_PROTOCOL,
         "reject missing waitForSegments");
  EXPECT(mpx_hls_validate_plex_url(
             "https://pms.local:32400/video/:/transcode/universal/start.m3u8?waitForSegments=0") ==
             MPX_ERR_PROTOCOL,
         "reject waitForSegments=0");

  /* Master playlist */
  const char *master_m3u8 =
      "#EXTM3U\n"
      "#EXT-X-STREAM-INF:BANDWIDTH=1500000,RESOLUTION=640x480,CODECS=\"avc1.4d401e,mp4a.40.2\"\n"
      "session/sess-gc-1/base/index.m3u8\n"
      "#EXT-X-STREAM-INF:BANDWIDTH=8000000,RESOLUTION=1920x1080,CODECS=\"avc1.640028,mp4a.40.2\"\n"
      "session/sess-gc-1/hd/index.m3u8\n";
  MpxHlsMaster master;
  EXPECT(mpx_hls_parse_master(
             master_m3u8, strlen(master_m3u8),
             "https://pms.local:32400/video/:/transcode/universal/start.m3u8?protocol=hls",
             &master) == MPX_ERR_PROTOCOL,
         "reject master start.m3u8 without waitForSegments=1");
  EXPECT(mpx_hls_parse_master(master_m3u8, strlen(master_m3u8), start_url,
                              &master) == MPX_OK,
         "parse master");
  EXPECT(master.variant_count == 2u, "2 variants");
  const MpxHlsVariant *t4v = mpx_hls_select_variant(&master, 2500000u, 480u);
  EXPECT(t4v != NULL && t4v->height == 480u, "select 480p for Tier 4");
  const MpxHlsVariant *t2v = mpx_hls_select_variant(&master, 12000000u, 1080u);
  EXPECT(t2v != NULL && t2v->height == 1080u, "select 1080p for Tier 2");

  /* Overlong URI (>512 bytes) MUST return MPX_ERR_BUFFER_TOO_SMALL (never silently truncate) */
  char overlong_uri[600];
  memset(overlong_uri, 'z', sizeof(overlong_uri) - 1u);
  overlong_uri[sizeof(overlong_uri) - 1u] = '\0';
  char overlong_m3u8[700];
  snprintf(overlong_m3u8, sizeof(overlong_m3u8),
           "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4.0,\n%s.ts\n",
           overlong_uri);
  MpxHlsSegmentRing ring;
  EXPECT(mpx_hls_ring_init(&ring) == MPX_OK, "ring init");
  EXPECT(mpx_hls_parse_media(&ring, overlong_m3u8, strlen(overlong_m3u8),
                             t4v->uri, NULL) == MPX_ERR_BUFFER_TOO_SMALL,
         "reject >512B URI without silent truncation");

  /* Media playlist: start.m3u8 requires waitForSegments=1, resolved variant index.m3u8 does NOT */
  const char *media_m3u8 =
      "#EXTM3U\n"
      "#EXT-X-TARGETDURATION:4\n"
      "#EXT-X-MEDIA-SEQUENCE:10\n"
      "#EXT-X-MAP:URI=\"init.mp4\"\n"
      "#EXTINF:4.000,\n"
      "seg_00010.ts\n"
      "#EXTINF:3.500,\n"
      "seg_00011.ts\n"
      "#EXT-X-ENDLIST\n";
  EXPECT(mpx_hls_ring_init(&ring) == MPX_OK, "ring init 2");
  EXPECT(mpx_hls_parse_media(
             &ring, media_m3u8, strlen(media_m3u8),
             "https://pms.local:32400/video/:/transcode/universal/start.m3u8?protocol=hls",
             NULL) == MPX_ERR_PROTOCOL,
         "reject start.m3u8 without waitForSegments=1");

  size_t added = 0u;
  /* Resolved variant media playlist index.m3u8 has NO waitForSegments=1 and MUST succeed */
  EXPECT(mpx_hls_parse_media(&ring, media_m3u8, strlen(media_m3u8), t4v->uri,
                             &added) == MPX_OK,
         "accept resolved variant index.m3u8 without waitForSegments=1");
  EXPECT(added == 2u && ring.count == 2u && ring.endlist, "2 segments + endlist");
  EXPECT(mpx_hls_ring_buffer_health_ms(&ring) == 7500u, "buffer health 7500ms");

  /* Re-parsing same playlist must deduplicate to 0 newly added */
  EXPECT(mpx_hls_parse_media(&ring, media_m3u8, strlen(media_m3u8), t4v->uri,
                             &added) == MPX_OK &&
             added == 0u,
         "media sequence dedup");

  MpxHlsSegment popped;
  EXPECT(mpx_hls_ring_pop(&ring, &popped) == MPX_OK &&
             popped.media_sequence == 10u && popped.duration_ms == 4000u,
         "pop seg 10");
  EXPECT(mpx_hls_ring_buffer_health_ms(&ring) == 3500u, "remaining 3500ms");

  /* 120-segment VOD playlist: segment 0 MUST be preserved (never evicted by >64 segments) */
  char vod120[8192];
  size_t vpos = (size_t)snprintf(
      vod120, sizeof(vod120),
      "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-MEDIA-SEQUENCE:0\n");
  for (unsigned int s = 0u; s < 120u; ++s) {
    vpos += (size_t)snprintf(vod120 + vpos, sizeof(vod120) - vpos,
                             "#EXTINF:4.000,\nseg_%05u.ts\n", s);
  }
  vpos += (size_t)snprintf(vod120 + vpos, sizeof(vod120) - vpos,
                           "#EXT-X-ENDLIST\n");
  EXPECT(mpx_hls_ring_init(&ring) == MPX_OK, "vod120 ring init");
  EXPECT(mpx_hls_parse_media(&ring, vod120, vpos, t4v->uri, &added) == MPX_OK,
         "parse 120-segment VOD playlist");
  EXPECT(added == MPX_HLS_MAX_SEGMENTS && ring.count == MPX_HLS_MAX_SEGMENTS,
         "vod120 buffered first 64 segments");
  const MpxHlsSegment *first_seg = mpx_hls_ring_peek(&ring, 0u);
  const MpxHlsSegment *last_seg = mpx_hls_ring_peek(&ring, 63u);
  EXPECT(first_seg != NULL && first_seg->media_sequence == 0u,
         "vod120 MUST preserve segment 0");
  EXPECT(last_seg != NULL && last_seg->media_sequence == 63u,
         "vod120 window tail is segment 63");

  /* Pop 10 segments, re-parse -> fills segments 64..73 without losing segment 10 */
  for (size_t i = 0u; i < 10u; ++i) {
    EXPECT(mpx_hls_ring_pop(&ring, &popped) == MPX_OK &&
               popped.media_sequence == i,
           "vod120 pop in order");
  }
  EXPECT(mpx_hls_parse_media(&ring, vod120, vpos, t4v->uri, &added) == MPX_OK &&
             added == 10u && ring.count == 64u,
         "vod120 refilled next 10 segments");
  EXPECT(mpx_hls_ring_peek(&ring, 0u)->media_sequence == 10u &&
             mpx_hls_ring_peek(&ring, 63u)->media_sequence == 73u,
         "vod120 advanced window 10..73");

  /* Seek window_start_seq to 80 -> buffers 80..119 */
  EXPECT(mpx_hls_ring_set_window(&ring, 80u) == MPX_OK, "vod120 set window 80");
  EXPECT(mpx_hls_parse_media(&ring, vod120, vpos, t4v->uri, &added) == MPX_OK &&
             added == 40u && ring.count == 40u,
         "vod120 windowed seek 80..119");
  EXPECT(mpx_hls_ring_peek(&ring, 0u)->media_sequence == 80u &&
             mpx_hls_ring_peek(&ring, 39u)->media_sequence == 119u,
         "vod120 window starts at 80 and ends at 119");

  /* Rolling live playlist (>64 segments, no ENDLIST) still evicts oldest to track live edge */
  char live80[6144];
  size_t lpos = (size_t)snprintf(
      live80, sizeof(live80),
      "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-MEDIA-SEQUENCE:100\n");
  for (unsigned int s = 0u; s < 80u; ++s) {
    lpos += (size_t)snprintf(live80 + lpos, sizeof(live80) - lpos,
                             "#EXTINF:4.000,\nlive_%05u.ts\n", 100u + s);
  }
  EXPECT(mpx_hls_ring_init(&ring) == MPX_OK, "live80 ring init");
  EXPECT(mpx_hls_parse_media(&ring, live80, lpos, t4v->uri, &added) == MPX_OK &&
             added == 80u && ring.count == MPX_HLS_MAX_SEGMENTS,
         "live80 evicts oldest for rolling live edge");
  EXPECT(mpx_hls_ring_peek(&ring, 0u)->media_sequence == 116u &&
             mpx_hls_ring_peek(&ring, 63u)->media_sequence == 179u,
         "live80 keeps latest 64 live segments 116..179");

  printf("  [PASS] mpx_hls (512B URIs + start.m3u8-only waitForSegments + 120-seg VOD + live)\n");
}

/* ---- Other alphabets ------------------------------------------------------- */

/* The most that a scanline of a picture stands out from both its neighbours. */
static int loneliest(int px[80][80]) {
  int most = 0;
  for (int y = 1; y < 79; ++y)
    for (int x = 0; x < 80; ++x) {
      const int u = px[y - 1][x], c = px[y][x], d = px[y + 1][x];
      const int out = c > u && c > d   ? c - (u > d ? u : d)
                      : c < u && c < d ? (u < d ? u : d) - c
                                       : 0;
      most = out > most ? out : most;
    }
  return most;
}

/* A text as the draw list spells it out for renderers. */
static const char *spelled_out(const char *text) {
  static MpxDrawList drawn;
  EXPECT(mpx_drawlist_reset(&drawn, MPX_TIER_4) == MPX_OK, "reset");
  EXPECT(mpx_draw_glyph_run(&drawn, (MpxRect){64, 64, 500, 26}, text,
                            0xFFFFFFFFu, 20u, MPX_ALIGN_LEFT, 0u) == MPX_OK,
         "'%s' is drawn", text);
  return drawn.cmd_count > 0u ? drawn.text_arena : "";
}

static void run_alphabet_tests(void) {
  static const struct {
    uint16_t first, last;
  } promised[] = {{0x0400, 0x0477}, {0x048A, 0x049D}, {0x04A0, 0x04FF}, {0x0388, 0x038A},
                  {0x038E, 0x03A1}, {0x03A3, 0x03CE}, {0x0531, 0x0556},
                  {0x0561, 0x0587}, {0x10D0, 0x10FA}, {0x00BC, 0x00BF},
                  {0x2153, 0x2154}, {0x215B, 0x215E}};
  static const struct {
    uint8_t px;
    bool crt;
  } sizes[] = {{20, true},  {29, true},  {20, false}, {23, false}, {26, false},
               {28, false}, {39, false}, {43, false}, {65, false}};
  static MpxCjkInk ink;
  size_t letters = 0u;
  for (size_t s = 0u; s < sizeof(sizes) / sizeof(sizes[0]); ++s)
    for (size_t i = 0u; i < sizeof(promised) / sizeof(promised[0]); ++i)
      for (uint32_t cp = promised[i].first; cp <= promised[i].last; ++cp) {
        if (cp == 0x046Cu)
          continue; /* An old yus, wider than its cell. */
        letters += s == 0u;
        EXPECT(mpx_cjk_has(cp) &&
                   mpx_cjk_draw(cp, sizes[s].px, sizes[s].crt, &ink) &&
                   ink.width > 0u && mpx_cjk_advance(cp, sizes[s].px, sizes[s].crt) > 0u,
               "U+%04" PRIX32 " has ink at %u px", cp, sizes[s].px);
        int32_t up, down;
        mpx_cjk_reach(cp, sizes[s].px, &up, &down);
        EXPECT(-ink.bearing_y <= up + 1 &&
                   ink.bearing_y + ink.height <= down + 1,
               "U+%04" PRIX32 " goes no further than it says at %u px", cp,
               sizes[s].px);
        if (!sizes[s].crt)
          continue;
        static int px[80][80];
        memset(px, 0, sizeof(px));
        for (size_t y = 0u; y < ink.height; ++y)
          for (size_t x = 0u; x < ink.width; ++x)
            px[y + 1u][x] = mpx_cjk_alpha(ink.rows, ink.stride, x, y);
        /* Four bits of coverage move each line by half a step. */
        EXPECT(loneliest(px) <= 24 + 17, "U+%04" PRIX32 " is steady at %u px: %d",
               cp, sizes[s].px, loneliest(px));
        static MpxCjkSheet sheet;
        const MpxCjkInk *fresh = NULL;
        memset(&sheet, 0, sizeof(sheet));
        mpx_cjk_sheet_next(&sheet);
        EXPECT(ink.width <= MPX_CJK_CELL && ink.height <= MPX_CJK_CELL + 3 &&
                   mpx_cjk_cell(&sheet, cp, sizes[s].px, &fresh) != NULL &&
                   fresh != NULL && fresh->height <= MPX_CJK_CELL,
               "U+%04" PRIX32 " fits a cell at %u px: %ux%u", cp, sizes[s].px,
               ink.width, ink.height);
      }

  /* Titles are bolder than text, as the atlas is: a plain stem says by how much. */
  EXPECT(mpx_cjk_draw(0x0406u, 28u, false, &ink), "a stem");
  uint32_t dark[2] = {0u, 0u};
  static const uint8_t weights[] = {28, 43};
  for (size_t i = 0u; i < 2u; ++i) {
    (void)mpx_cjk_draw(0x0406u, weights[i], false, &ink);
    for (size_t x = 0u; x < ink.width; ++x)
      dark[i] += mpx_cjk_alpha(ink.rows, ink.stride, x, ink.height / 2u);
    dark[i] = dark[i] * 100u / weights[i];
  }
  EXPECT(dark[1] * 10u > dark[0] * 12u, "bolder titles: %" PRIu32 ", %" PRIu32,
         dark[0], dark[1]);

  /* Vietnamese is letters of the atlas under accents of the atlas: never a box,
   * and no lone scanline on a CRT where they meet. */
  static const uint16_t beyond[] = {0x0102, 0x0110, 0x0128, 0x0168, 0x01A0, 0x01AF};
  for (uint32_t i = 0u; i < 0x5Au + 12u; ++i) {
    const uint32_t cp =
        i < 0x5Au ? 0x1EA0u + i : beyond[(i - 0x5Au) / 2u] + (i & 1u);
    uint32_t spelled[MPX_FONT_SPELLING_MAX];
    const size_t n = mpx_font_spell(cp, spelled);
    EXPECT(n > 0u && spelled[0] < 0xE000u && !mpx_cjk_has(spelled[0]),
           "U+%04" PRIX32 " is a letter of the atlas", cp);
    for (size_t s = 0u; s < 2u; ++s) {
      const MpxFontFace *face = mpx_font_atlas_select(sizes[s].px, 1u, NULL);
      static int px[80][80];
      memset(px, 0, sizeof(px));
      int pen = 16;
      for (size_t k = 0u; k < n; ++k) {
        const MpxFontGlyph *g = &face->glyphs[mpx_font_atlas_slot(spelled[k])];
        const uint8_t *a = mpx_font_atlas_pixels() + g->offset;
        for (int y = 0; y < g->height; ++y)
          for (int x = 0; x < g->width; ++x) {
            int *under = &px[45 + g->bearing_y + y][pen + g->bearing_x + x];
            const int over = a[y * g->width + x];
            *under = over + *under * (255 - over) / 255;
          }
        pen += g->advance_px;
      }
      EXPECT(loneliest(px) <= 24, "U+%04" PRIX32 " is steady at %u px: %d", cp,
             sizes[s].px, loneliest(px));
    }
  }

  /* Taken apart as file systems do, or with the dot last as older text has it. */
  static const char *const same[][2] = {
      {"Tie\u0302\u0301ng Vie\u0323\u0302t", "Tiếng Việt"},
      {"Vi\u00ea\u0323t", "Việt"},
      {"tho\u031b\u0300 u\u031b\u0323", "thờ ự"},
      {"\u0418\u0306\u043e\u0433 \u0415\u0308\u043b\u043a\u0430", "Йог Ёлка"},
      {"\u0397\u0301 \u03b9\u0308\u0301", "Ή ΐ"},
      {"Ame\u0301lie", "Amélie"}};
  for (size_t i = 0u; i < sizeof(same) / sizeof(same[0]); ++i) {
    char whole[128];
    snprintf(whole, sizeof(whole), "%s", spelled_out(same[i][1]));
    EXPECT(!strcmp(spelled_out(same[i][0]), whole), "'%s' is put together",
           same[i][1]);
  }
  EXPECT(!strcmp(spelled_out("ᲡᲢᲐᲢᲘ"), "სტატი"),
         "Georgian headline letters read as the usual ones");

  /* A line grows for a capital with two accents, and its letters stay level with
   * those of others, at the bottom of the safe area too. */
  static MpxDrawList list;
  EXPECT(mpx_drawlist_reset(&list, MPX_TIER_4) == MPX_OK, "reset");
  const MpxRect safe = list.layout.safe_rect;
  const MpxRect mid = {64, 200, 300, 26},
                low = {64, (int16_t)(safe.y + safe.h - 24), 300, 24};
  EXPECT(mpx_draw_glyph_run(&list, mid, "Xem", ~0u, 20u, MPX_ALIGN_LEFT, 0u) ==
                 MPX_OK &&
             mpx_draw_glyph_run(&list, mid, "ẾM", ~0u, 20u, MPX_ALIGN_LEFT,
                                0u) == MPX_OK &&
             mpx_draw_glyph_run(&list, low, "ẾM", ~0u, 20u, MPX_ALIGN_LEFT,
                                0u) == MPX_OK,
         "lines of capitals");
  const MpxRect plain = list.cmds[0].rect, grown = list.cmds[1].rect,
                raised = list.cmds[2].rect;
  EXPECT(plain.y == mid.y && plain.h == mid.h, "a plain line keeps its box");
  const int drops[] = {list.cmds[1].data.glyph_run.drop,
                       list.cmds[2].data.glyph_run.drop};
  EXPECT(grown.y <= mid.y - 4 && (grown.y & 1) == 0 && (grown.h & 1) == 0 &&
             grown.y + grown.h / 2 + drops[0] == mid.y + mid.h / 2,
         "a tall one grows, and its text stays level: %d+%d, %d", grown.y,
         grown.h, drops[0]);
  EXPECT(raised.y < low.y && raised.y + raised.h == low.y + low.h &&
             raised.y + raised.h / 2 + drops[1] == low.y + low.h / 2,
         "even at the edge of the screen: %d+%d, %d", raised.y, raised.h,
         drops[1]);
  printf("  [PASS] alphabets (%zu promised letters, 9 sizes, Vietnamese, "
         "composed text, room for accents)\n",
         letters);
}

/* ---- Chinese, Japanese and Korean ----------------------------------------- */

static uint32_t only(const char *text) {
  return mpx_cjk_next(&text, text + strlen(text));
}

static void run_cjk_tests(void) {
  static MpxCjkInk ink, again;
  /* What is promised: all of GBK's ideographs, all of modern Hangul, and kana.
   * JIS X 0208, GB 2312, Big5 and KS X 1001 lie within. */
  size_t letters = 0u;
  static const uint32_t promised[][2] = {
      {0x4E00, 0x9FA5}, {0xAC00, 0xD7A3}, {0x3041, 0x3096}, {0x30A1, 0x30FE},
      {0x3001, 0x3003}, {0x3005, 0x3017}, {0xFF01, 0xFF5E}, {0xFF61, 0xFF9F},
      {0x3105, 0x3129}, {0x3131, 0x3163}, {0x2160, 0x2169}, {0x2460, 0x2473}};
  for (size_t i = 0u; i < sizeof(promised) / sizeof(promised[0]); ++i)
    for (uint32_t cp = promised[i][0]; cp <= promised[i][1]; ++cp, ++letters)
      EXPECT(mpx_cjk_has(cp), "U+%04" PRIX32 " can be drawn", cp);
  /* Names use a few from beyond them. */
  EXPECT(mpx_cjk_has(only("\u9ad9")) && mpx_cjk_has(only("\ufa11")) &&
             mpx_cjk_has(only("\u5586")) && mpx_cjk_has(only("\u5803")),
         "the characters of common names");
  EXPECT(!mpx_cjk_has(0x25B6u) && !mpx_cjk_has('A') && !mpx_cjk_has(0x20BB7u) &&
             !mpx_cjk_has(0x0E01u) && !mpx_cjk_has(0xFFFFFFFFu),
         "and nothing that is Inter's or that nobody has");

  /* Each has ink, inside its line and its place, at every size of text. The
   * CRT's fit the cells of a GPU sheet. */
  static const struct {
    uint8_t px;
    bool crt;
  } sizes[] = {{20, true}, {29, true}, {20, false}, {23, false}, {26, false},
               {28, false}, {39, false}, {43, false}, {65, false}};
  for (size_t s = 0u; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
    const int px = sizes[s].px;
    int tall = 0, broad = 0, above = 0, below = 0;
    for (uint32_t cp = 0x3041u; cp <= 0xD7A3u; cp += cp < 0x4E00u ? 1u : 11u) {
      if (!mpx_cjk_has(cp))
        continue;
      EXPECT(mpx_cjk_draw(cp, sizes[s].px, sizes[s].crt, &ink) &&
                 ink.width > 0u,
             "U+%04" PRIX32 " has ink at %d px", cp, px);
      tall = ink.height > tall ? ink.height : tall;
      broad = ink.width > broad ? ink.width : broad;
      above = -ink.bearing_y > above ? -ink.bearing_y : above;
      below = ink.bearing_y + ink.height > below ? ink.bearing_y + ink.height
                                                 : below;
    }
    EXPECT(!sizes[s].crt || (tall <= MPX_CJK_CELL && broad <= MPX_CJK_CELL),
           "%d px letters fit a cell: %dx%d", px, broad, tall);
    EXPECT(above <= px + 1 && below * 4 <= px + 4,
           "%d px letters stay in their line: %d up, %d down", px, above, below);
  }

  /* One character, as each country writes it. */
  const uint32_t bone = only("\u9aa8");
  EXPECT(mpx_cjk_in(bone, MPX_CJK_FORM_CHINA) == bone + MPX_CJK_CHINA &&
             mpx_cjk_in(bone, MPX_CJK_FORM_JAPAN) == bone &&
             mpx_cjk_in(only("\u4e00"), MPX_CJK_FORM_CHINA) == only("\u4e00"),
         "a second shape only where there is one");
  EXPECT(mpx_cjk_draw(bone, 28u, false, &ink) &&
             mpx_cjk_draw(bone + MPX_CJK_CHINA, 28u, false, &again) &&
             memcmp(&ink, &again, sizeof(ink)) != 0,
         "and it is another shape");
  static const struct {
    const char *text;
    MpxCjkForm otherwise, form;
  } texts[] = {
      {"\u9b3c\u6ec5\u306e\u5203", MPX_CJK_FORM_CHINA, MPX_CJK_FORM_JAPAN},
      {"\u5367\u864e\u85cf\u9f99", MPX_CJK_FORM_JAPAN, MPX_CJK_FORM_CHINA},
      {"\u6211\u5011\u8207\u60e1\u7684\u8ddd\u96e2", MPX_CJK_FORM_CHINA,
       MPX_CJK_FORM_TAIWAN},
      {"\u6771\u4eac", MPX_CJK_FORM_TAIWAN, MPX_CJK_FORM_TAIWAN},
      {"Inception", MPX_CJK_FORM_CHINA, MPX_CJK_FORM_CHINA}};
  for (size_t i = 0u; i < sizeof(texts) / sizeof(texts[0]); ++i)
    EXPECT(mpx_cjk_form_of(texts[i].text, strlen(texts[i].text),
                           texts[i].otherwise) == texts[i].form,
           "'%s' is written the way of %d", texts[i].text, (int)texts[i].form);

  /* File names from a Mac take letters apart. */
  EXPECT(only("\u304b\u3099") == 0x304Cu && only("\u30cf\u309a") == 0x30D1u &&
             only("\u30a6\u3099") == 0x30F4u && only("\u3064\u3099") == 0x3065u &&
             only("\u3042\u3099") == 0x3042u && only("\u30f3\u3099") == 0x30F3u,
         "kana and their marks");
  EXPECT(only("\u1100\u1175") == 0xAE30u &&
             only("\u110e\u116e\u11bc") == 0xCDA9u && only("\u1100x") == 0x1100u,
         "the letters of a syllable");

  /* A sheet with far fewer cells than there are letters. In every frame, what
   * a cell showed in this one and the last is still in it at the end. */
  static MpxCjkSheet sheet;
  static MpxCjkInk held[MPX_CJK_CELLS];
  static uint32_t shown[3][400], cell_of[3][400];
  memset(&sheet, 0, sizeof(sheet));
  sheet.safe = 1u;
  size_t refused = 0u, right = 0u;
  for (uint32_t f = 0u; f < 60u; ++f) {
    mpx_cjk_sheet_next(&sheet);
    const uint32_t count = f % 5u == 4u ? 400u : 90u;
    for (uint32_t i = 0u; i < 400u; ++i) {
      shown[f % 2u][i] = 0u;
      if (i >= count)
        continue;
      const uint32_t cp = 0x4E00u + (f / 3u * 53u + i * 7u) % 20000u;
      const MpxCjkInk *fresh;
      const MpxCjkCell *cell = mpx_cjk_cell(&sheet, cp, 20u, &fresh);
      if (cell == NULL) {
        ++refused;
        continue;
      }
      const size_t at = (size_t)(cell - sheet.cells);
      if (fresh != NULL)
        held[at] = *fresh;
      shown[f % 2u][i] = cp;
      cell_of[f % 2u][i] = (uint32_t)at;
    }
    for (uint32_t old = 0u; old < 2u; ++old)
      for (uint32_t i = 0u; i < 400u; ++i)
        if (shown[old][i] != 0u) {
          (void)mpx_cjk_draw(shown[old][i], 20u, true, &ink);
          const MpxCjkInk *was = &held[cell_of[old][i]];
          const bool same = was->width == ink.width &&
                            was->height == ink.height &&
                            !memcmp(was->rows, ink.rows,
                                    (size_t)ink.stride * ink.height);
          right += same;
          EXPECT(same, "frame %" PRIu32 " still shows U+%04" PRIX32, f,
                 shown[old][i]);
        }
  }
  EXPECT(refused > 0u && right > 5000u,
         "letters over the limit are turned away (%zu), never mixed up", refused);

  /* The software renderer's own cache: a page of more letters than it holds,
   * drawn twice, and once more by a cache that has seen another page between.
   * Titles take the most room, so their letters are overwritten soonest. */
  enum { ROWS = 22, COLS = 46, LINE = 46, PX = 39 };
  static MpxDrawList list;
  static MpxFbRenderer renderer;
  static uint32_t frame[3][1920 * 1080];
  mpx_fb_renderer_init(&renderer, NULL, 0u);
  for (size_t pass = 0u; pass < 3u; ++pass) {
    for (size_t page = pass == 2u ? 0u : 1u; page < 2u; ++page) {
      EXPECT(mpx_drawlist_reset(&list, MPX_TIER_2) == MPX_OK, "reset");
      uint32_t cp = page == 0u ? 0x4E00u : 0xAC00u;
      for (int row = 0; row < ROWS; ++row) {
        char text[COLS * 3 + 1];
        size_t n = 0u;
        for (int col = 0; col < COLS; ++col, cp += 3u) {
          text[n++] = (char)(0xE0u | cp >> 12);
          text[n++] = (char)(0x80u | (cp >> 6 & 63u));
          text[n++] = (char)(0x80u | (cp & 63u));
        }
        text[n] = '\0';
        EXPECT(mpx_draw_glyph_run(&list,
                                  (MpxRect){48, (int16_t)(30 + row * LINE), 1824, LINE},
                                  text, UINT32_C(0xFFFFFFFF), PX,
                                  MPX_ALIGN_LEFT, 0u) == MPX_OK,
               "row %d", row);
      }
      MpxFbTarget target = {frame[pass], 1920, 1080, 1920,
                            MPX_FB_PIX_RGBA8888, false};
      EXPECT(mpx_fb_render_drawlist(&renderer, &target, &list) == MPX_OK,
             "render");
    }
  }
  EXPECT(!memcmp(frame[0], frame[1], sizeof(frame[0])) &&
             !memcmp(frame[0], frame[2], sizeof(frame[0])),
         "a thousand large letters are the same whatever was drawn before");
  const uint32_t one = 0xAC00u + 3u * (COLS * 20u + 11u);
  (void)mpx_cjk_draw(one, PX, false, &ink);
  size_t off = 0u;
  const int32_t x0 = 48 + 11 * mpx_cjk_advance(one, PX, false) + ink.bearing_x;
  const int32_t baseline =
      30 + 20 * LINE +
      (LINE + mpx_font_atlas_select(PX, 0u, NULL)->cap_height) / 2;
  const uint32_t under = mpx_multiplex_palette().bg_canvas >> 24;
  for (size_t y = 0u; y < ink.height; ++y)
    for (size_t x = 0u; x < ink.width; ++x) {
      const uint32_t a = mpx_cjk_alpha(ink.rows, ink.stride, x, y);
      const uint32_t want = (255u * a + under * (255u - a) + 127u) / 255u;
      off += frame[0][(size_t)(baseline + ink.bearing_y + (int32_t)y) * 1920u +
                      (size_t)x0 + x] >> 24 != want;
    }
  EXPECT(off == 0u, "and are the letters asked for (%zu px off)", off);
  printf("  [PASS] mpx_cjk (%zu promised letters, 9 sizes, 3 regions, caches "
         "past their limit)\n",
         letters);
}

static void run_atlas_tests(void) {
  {
    /* An emoji is one character the font does not have, not four. */
    static const char text[] = "\xF0\x9F\x8E\x84x";
    const char *p = text, *end = text + sizeof(text) - 1u;
    uint32_t tree = mpx_utf8_next(&p, end), x = mpx_utf8_next(&p, end);
    EXPECT(tree == 0x1F384u && x == 'x' && p == end,
           "decode an emoji (U+%04" PRIX32 ", then U+%04" PRIX32 ")", tree, x);
    EXPECT(mpx_font_measure_text_px(text, 4u, 20u, 0u) == 0,
           "a text reads the same without its emoji");
    p = text;
    EXPECT(mpx_utf8_next(&p, text + 3) == '?' && p <= text + 3,
           "a cut character stays inside the text");
  }
  const uint8_t hd[] = {20, 23, 26, 28, 39, 43, 65};
  for (unsigned px = 0; px <= UINT8_MAX; ++px) {
    EXPECT(!mpx_font_atlas_select((uint8_t)px, 0u, NULL)->deflicker_480i,
           "HD request %u selected a CRT face", px);
  }
  for (size_t i = 0; i < sizeof(hd); ++i) {
    uint16_t scale = 0;
    const MpxFontFace *face = mpx_font_atlas_select(hd[i], 0u, &scale);
    EXPECT(face->px_size == hd[i] && scale == 256u, "native HD %u", hd[i]);
  }
  EXPECT(MPX_FONT_ATLAS_BYTES +
                 MPX_FONT_FACE_COUNT *
                     (sizeof(MpxFontFace) +
                      MPX_FONT_GLYPH_COUNT * sizeof(MpxFontGlyph)) <=
             641u * 1024u,
         "atlas and metrics fit within 641 KiB");

  /* The play triangle is whole, mirrored about its axis, and sits level with
   * the capitals beside it on every face. */
  const uint8_t crt[] = {20, 29};
  for (size_t i = 0; i < sizeof(hd) + sizeof(crt); ++i) {
    const bool is_crt = i >= sizeof(hd);
    const uint8_t px = is_crt ? crt[i - sizeof(hd)] : hd[i];
    const MpxFontFace *face =
        mpx_font_atlas_select(px, is_crt ? 1u : 0u, NULL);
    const MpxFontGlyph *g = &face->glyphs[mpx_font_atlas_slot(0x25B6u)];
    const uint8_t *ink = mpx_font_atlas_pixels() + g->offset;
    bool mirrored = true;
    for (size_t y = 0; y < g->height; ++y)
      mirrored = mirrored && memcmp(ink + y * g->width,
                                    ink + (g->height - 1u - y) * g->width,
                                    g->width) == 0;
    EXPECT(mirrored, "%s %u play triangle is lopsided", is_crt ? "CRT" : "HD",
           (unsigned)px);
    /* Twice the distance between glyph centre and cap-height centre. */
    int off = 2 * g->bearing_y + g->height + face->cap_height;
    EXPECT(off >= -1 && off <= 1, "%s %u play triangle is %d/2 px off centre",
           is_crt ? "CRT" : "HD", (unsigned)px, off);
  }
}

typedef struct LiveWireCapture {
  char frames[16][512];
  size_t count;
  const char *next_rx;
} LiveWireCapture;

static MpxStatus cap_ws_connect(void *ctx, const char *url, uint32_t *handle) {
  (void)ctx;
  (void)url;
  *handle = 1u;
  return MPX_OK;
}

static MpxStatus cap_ws_send(void *ctx, uint32_t handle, const uint8_t *buf,
                             size_t len) {
  (void)handle;
  LiveWireCapture *cap = (LiveWireCapture *)ctx;
  if (cap->count < 16u && len < sizeof(cap->frames[0])) {
    memcpy(cap->frames[cap->count], buf, len);
    cap->frames[cap->count][len] = '\0';
    cap->count++;
  }
  return MPX_OK;
}

static MpxStatus cap_ws_poll(void *ctx, uint32_t handle, uint8_t *buf,
                             size_t cap_len, size_t *out_len) {
  (void)handle;
  LiveWireCapture *cap = (LiveWireCapture *)ctx;
  if (cap->next_rx == NULL) {
    return MPX_ERR_INCOMPLETE;
  }
  size_t n = strlen(cap->next_rx);
  if (n > cap_len) {
    return MPX_ERR_BUFFER_TOO_SMALL;
  }
  memcpy(buf, cap->next_rx, n);
  *out_len = n;
  cap->next_rx = NULL;
  return MPX_OK;
}

static MpxStatus cap_ws_lost(void *ctx, uint32_t handle, uint8_t *buf,
                             size_t cap_len, size_t *out_len) {
  (void)ctx;
  (void)handle;
  (void)buf;
  (void)cap_len;
  (void)out_len;
  return MPX_ERR_IO;
}

static MpxStatus cap_ws_close(void *ctx, uint32_t handle) {
  (void)ctx;
  (void)handle;
  return MPX_OK;
}

static MpxStatus cap_http_unused(void *ctx, const char *method, const char *url,
                                 const char *headers, const uint8_t *body,
                                 size_t body_len, uint8_t *out_buf,
                                 size_t out_cap, MpxHttpResponse *out_resp) {
  (void)ctx;
  (void)method;
  (void)url;
  (void)headers;
  (void)body;
  (void)body_len;
  (void)out_buf;
  (void)out_cap;
  (void)out_resp;
  return MPX_ERR_UNSUPPORTED;
}

static uint64_t room_u64(JsonCursor obj, const char *key, const char *id) {
  JsonCursor val;
  uint64_t out = 0u;
  EXPECT(json_find_field(obj, key, &val) && json_parse_u64(&val, &out),
         "%s: %s", id, key);
  return out;
}

static bool room_bool(JsonCursor obj, const char *key, const char *id) {
  JsonCursor val;
  bool out = false;
  EXPECT(json_find_field(obj, key, &val) && json_parse_bool(&val, &out),
         "%s: %s", id, key);
  return out;
}

/* Seconds on the wire, in milliseconds. */
static double room_ms(JsonCursor obj, const char *key, const char *id) {
  JsonCursor val;
  double out = 0.0;
  EXPECT(json_find_field(obj, key, &val) && json_parse_double(&val, &out),
         "%s: %s", id, key);
  return out * 1000.0;
}

/* What the client sent for a tick against the case's "answer". */
static void check_room_answer(const char *sent, JsonCursor want,
                              const char *id) {
  JsonCursor root = {sent, sent + strlen(sent)}, state, play, counters, ping;
  if (!json_find_field(root, "State", &state) ||
      !json_find_field(state, "playstate", &play) ||
      !json_find_field(state, "ignoringOnTheFly", &counters) ||
      !json_find_field(state, "ping", &ping)) {
    EXPECT(false, "%s: not an answer: %s", id, sent);
    return;
  }
  double at = room_ms(play, "position", id);
  double want_at = (double)room_u64(want, "positionMs", id);
  EXPECT(fabs(at - want_at) <= 1.0, "%s: answered %.1f, expected %.1f", id, at,
         want_at);
  EXPECT(room_bool(play, "paused", id) == room_bool(want, "paused", id),
         "%s: answered paused", id);
  EXPECT(room_u64(counters, "server", id) == room_u64(want, "server", id),
         "%s: answered server counter", id);
  JsonCursor val;
  bool carries = json_find_field(want, "claim", &val);
  EXPECT(room_u64(counters, "client", id) ==
             (carries ? room_u64(want, "claim", id) : 0u),
         "%s: claim in %s", id, sent);
  EXPECT(room_bool(play, "doSeek", id) == carries, "%s: doSeek", id);
  bool trip = json_find_field(want, "clientRttMs", &val);
  EXPECT(json_find_field(ping, "clientRtt", &val) == trip, "%s: clientRtt: %s",
         id, sent);
  if (trip) {
    EXPECT(fabs(room_ms(ping, "clientRtt", id) -
                (double)room_u64(want, "clientRttMs", id)) <= 1.0,
           "%s: clientRtt: %s", id, sent);
  }
}

/* Connects, and has the server answer with the name in at's "joinedAs". */
static void join_room(MpxPlexClient *plex, MpxApp *app, LiveWireCapture *wire,
                      JsonCursor at, const char *id) {
  JsonCursor val;
  char name[32] = {0}, hello[96];
  MpxSyncEvent evt;
  EXPECT(json_find_field(at, "joinedAs", &val) &&
             json_parse_string(&val, name, sizeof(name)),
         "%s: joinedAs", id);
  snprintf(hello, sizeof(hello), "{\"Hello\":{\"username\":\"%s\"}}", name);
  EXPECT(mpx_plex_ws_connect(plex, "room-1") == MPX_OK, "%s: connect", id);
  wire->next_rx = hello;
  EXPECT(mpx_plex_ws_poll_room(plex, app, 0u, &evt) == MPX_ERR_INCOMPLETE,
         "%s: hello", id);
}

/* Plays spec/conformance/room.vectors.json through the real session. */
static void run_room_vectors(JsonCursor root) {
  static MpxApp app;
  JsonCursor arr, item, val;
  EXPECT(json_find_field(root, "roomVectors", &arr), "missing roomVectors");
  EXPECT(json_find_field(root, "silentLink", &val), "missing silentLink");
  uint64_t probe_after = room_u64(val, "probeAfterMs", "silentLink");
  uint64_t give_up_after = room_u64(val, "giveUpAfterMs", "silentLink");
  EXPECT(json_find_field(root, "unansweredClaim", &val) &&
             room_u64(val, "giveUpAfterMs", "unansweredClaim") ==
                 MPX_SYNC_CLAIM_WAIT_MS,
         "unansweredClaim");
  bool first = true;
  size_t count = 0u;
  while (json_next_array_item(&arr, &first, &item)) {
    count++;
    char id[80] = {0};
    EXPECT(json_find_field(item, "id", &val) &&
               json_parse_string(&val, id, sizeof(id)),
           "room vector id");
    LiveWireCapture wire;
    memset(&wire, 0, sizeof(wire));
    uint8_t io_buf[1024];
    MpxNetHal net = {.ctx = &wire,
                     .http_request = cap_http_unused,
                     .ws_connect = cap_ws_connect,
                     .ws_send = cap_ws_send,
                     .ws_poll = cap_ws_poll,
                     .ws_close = cap_ws_close};
    MpxPlexClient plex;
    EXPECT(mpx_plex_init(&plex, net, (MpxStorageHal){0}, "https://plex.tv",
                         "alice", io_buf, sizeof(io_buf)) == MPX_OK &&
               mpx_plex_set_endpoints(&plex, "https://plex.tv",
                                      "https://pms.plex.direct:32400",
                                      "https://syncplay.plex.tv") == MPX_OK,
           "%s: client", id);
    snprintf(plex.token, sizeof(plex.token), "live-token");
    EXPECT(plex.ws_idle_ping_ms == probe_after &&
               plex.ws_pong_timeout_ms == give_up_after,
           "silent link");
    EXPECT(mpx_app_init(&app, NULL, 0u) == MPX_OK &&
               mpx_sync_init(&app.sync, "alice", 0u, true, 0u, 0u,
                             mpx_drift_config_default()) == MPX_OK,
           "%s: room", id);

    join_room(&plex, &app, &wire, item, id);

    JsonCursor steps, step;
    EXPECT(json_find_field(item, "steps", &steps), "%s: steps", id);
    bool first_step = true;
    size_t at = 0u;
    while (json_next_array_item(&steps, &first_step, &step)) {
      at++;
      char kind[32] = {0}, label[96], frame[512];
      snprintf(label, sizeof(label), "%s step %zu", id, at);
      EXPECT(json_find_field(step, "kind", &val) &&
                 json_parse_string(&val, kind, sizeof(kind)),
             "%s: kind", label);
      MpxSyncEvent evt = {.now_ms = room_u64(step, "nowMs", label)};
      wire.count = 0u;
      bool rejoin = strcmp(kind, "rejoin") == 0;
      if (rejoin) {
        net.ws_poll = cap_ws_poll;
        plex.net = net;
        join_room(&plex, &app, &wire, step, label);
        wire.count = 0u;
      }
      if (rejoin || strcmp(kind, "server_state") == 0) {
        JsonCursor player;
        uint64_t player_ms = 0u;
        EXPECT(json_find_field(step, "playerMs", &player), "%s: playerMs",
               label);
        bool measured = *player.p != 'n';
        EXPECT(!measured || json_parse_u64(&player, &player_ms), "%s: playerMs",
               label);
        EXPECT(json_find_field(step, "frame", &val) &&
                   (size_t)(val.end - val.p) < sizeof(frame),
               "%s: frame", label);
        snprintf(frame, sizeof(frame), "%.*s", (int)(val.end - val.p), val.p);
        wire.next_rx = frame;
        mpx_plex_ws_set_local_position(&plex, measured, player_ms);
        MpxStatus st = mpx_plex_ws_poll_room(&plex, &app, evt.now_ms, &evt);
        EXPECT(st == MPX_OK || st == MPX_ERR_INCOMPLETE, "%s: poll %d", label,
               (int)st);
        if (st == MPX_OK) {
          evt.has_local_position = measured;
          evt.local_position_ms = player_ms;
          (void)mpx_sync_apply(&app.sync, &evt);
        }
        /* A numbered frame needs no answer here. */
        EXPECT(json_find_field(step, "answer", &val) &&
                   wire.count == (*val.p == 'n' ? 0u : 1u),
               "%s: %zu answers", label, wire.count);
        if (wire.count == 1u && *val.p != 'n') {
          check_room_answer(wire.frames[0], val, label);
        }
      } else if (strncmp(kind, "local_", 6u) == 0) {
        evt.kind = strcmp(kind, "local_pause") == 0  ? MPX_SYNC_EVT_LOCAL_PAUSE
                   : strcmp(kind, "local_play") == 0 ? MPX_SYNC_EVT_LOCAL_PLAY
                                                     : MPX_SYNC_EVT_LOCAL_SEEK;
        evt.position_ms = room_u64(step, "positionMs", label);
        MpxSyncOutcome out = mpx_sync_apply(&app.sync, &evt);
        EXPECT(mpx_plex_ws_send_state_ex(&plex, out.command_id, out.position_ms,
                                         out.paused, true,
                                         evt.now_ms) == MPX_OK,
               "%s: send", label);
      } else if (strcmp(kind, "socket_lost") == 0) {
        net.ws_poll = cap_ws_lost;
        plex.net = net;
        EXPECT(mpx_plex_ws_poll_room(&plex, &app, evt.now_ms, &evt) ==
                       MPX_ERR_IO &&
                   !plex.ws_connected,
               "%s: lost", label);
      } else {
        EXPECT(false, "%s: unknown step %s", label, kind);
      }

      JsonCursor room;
      char authority[16] = {0};
      EXPECT(json_find_field(step, "room", &room) &&
                 json_find_field(room, "authority", &val) &&
                 json_parse_string(&val, authority, sizeof(authority)),
             "%s: room", label);
      EXPECT(app.sync.command_id == room_u64(room, "commandId", label),
             "%s: commandId is %" PRIu64, label, app.sync.command_id);
      EXPECT((app.sync.authority == MPX_AUTH_CLAIMED) ==
                 (strcmp(authority, "claimed") == 0),
             "%s: not %s", label, authority);
      EXPECT(app.sync.paused == room_bool(room, "paused", label), "%s: paused",
             label);
      EXPECT(fabs((double)app.sync.position_ms -
                  (double)room_u64(room, "positionMs", label)) <= 1.0,
             "%s: positionMs is %" PRIu64, label, app.sync.position_ms);
    }
    EXPECT(at > 0u && json_array_done(&steps), "%s stopped at step %zu", id, at);
  }
  EXPECT(count > 0u && json_array_done(&arr), "roomVectors stopped at %zu",
         count);
  printf("  [PASS] roomVectors (%zu vectors)\n", count);
}

/* The formatting cases of spec/conformance/parity.contract.json. */
static void run_format_vectors(JsonCursor root) {
  static const char *const groups[] = {"episodeCode", "duration",
                                       "remainingTime", "itemCount"};
  JsonCursor formatting, arr, item, val;
  EXPECT(json_find_field(root, "formatting", &formatting), "formatting");
  size_t total = 0u;
  for (size_t g = 0u; g < sizeof(groups) / sizeof(groups[0]); ++g) {
    const char *group = groups[g];
    if (!json_find_field(formatting, group, &arr)) {
      EXPECT(false, "missing %s", group);
      continue;
    }
    bool first = true;
    size_t count = 0u;
    while (json_next_array_item(&arr, &first, &item)) {
      count++;
      char want[64] = {0}, got[64] = {0};
      EXPECT(json_find_field(item, "expected", &val) &&
                 json_parse_string(&val, want, sizeof(want)),
             "%s %zu: expected", group, count);
      if (g == 0u)
        mpx_format_episode_code((uint32_t)room_u64(item, "season", group),
                                (uint32_t)room_u64(item, "episode", group),
                                got, sizeof(got));
      else if (g == 1u)
        mpx_format_duration(room_u64(item, "durationMs", group), got,
                            sizeof(got));
      else if (g == 2u)
        mpx_format_remaining_time(room_u64(item, "durationMs", group),
                                  room_u64(item, "viewOffsetMs", group), got,
                                  sizeof(got));
      else
        mpx_format_item_count((size_t)room_u64(item, "count", group), got,
                              sizeof(got));
      EXPECT(strcmp(got, want) == 0, "%s %zu: got '%s', expected '%s'", group,
             count, got, want);
    }
    EXPECT(count > 0u && json_array_done(&arr), "%s stopped at %zu", group,
           count);
    total += count;
  }
  printf("  [PASS] formatting (%zu vectors)\n", total);
}

static void run_live_parity_tests(void) {
  static MpxApp live_app;
  EXPECT(mpx_app_init(&live_app, NULL, 0u) == MPX_OK, "live app init");

  /* Live SyncPlay wire compliance test for syncplay.plex.tv */
  LiveWireCapture wire;
  memset(&wire, 0, sizeof(wire));
  uint8_t io_buf[1024];
  MpxNetHal net = {.ctx = &wire,
                   .http_request = cap_http_unused,
                   .ws_connect = cap_ws_connect,
                   .ws_send = cap_ws_send,
                   .ws_poll = cap_ws_poll,
                   .ws_close = cap_ws_close};
  MpxPlexClient plex;
  EXPECT(mpx_plex_init(&plex, net, (MpxStorageHal){0}, "https://plex.tv",
                       "console-live-1", io_buf, sizeof(io_buf)) == MPX_OK,
         "live plex init");
  EXPECT(mpx_plex_set_endpoints(&plex, "https://plex.tv",
                                "https://pms.plex.direct:32400",
                                "https://syncplay.plex.tv") == MPX_OK,
         "live endpoints");
  snprintf(plex.token, sizeof(plex.token), "live-token");
  EXPECT(mpx_plex_ws_connect_for_media(
             &plex, "room-live-1",
             "server://pms/com.plexapp.plugins.library/library/metadata/42") ==
             MPX_OK,
         "live ws connect");
  EXPECT(mpx_plex_ws_send_ready(&plex, true) == MPX_OK, "live ws send ready");
  EXPECT(mpx_plex_ws_send_state_ex(&plex, 1u, 15250u, false, true, 5000u) ==
             MPX_OK,
         "live ws send state");
  /* Trigger 15s idle liveness probe -> must emit {"List":{}}, NEVER Ping */
  MpxSyncEvent evt;
  EXPECT(mpx_plex_ws_poll_room(&plex, &live_app, 0u, &evt) ==
             MPX_ERR_INCOMPLETE,
         "liveness start");
  EXPECT(mpx_plex_ws_poll_room(&plex, &live_app, 15000u, &evt) ==
             MPX_ERR_INCOMPLETE,
         "liveness probe");
  /* Inbound Ping on live Plex must NEVER emit Pong */
  wire.next_rx = "{\"Ping\":12345}";
  EXPECT(mpx_plex_ws_poll_room(&plex, &live_app, 15100u, &evt) ==
             MPX_ERR_INCOMPLETE,
         "ignore ping on live");
  EXPECT(mpx_plex_ws_close(&plex) == MPX_OK, "live ws close");

  EXPECT(wire.count == 6u, "expected 6 live outbound frames, got %zu",
         wire.count);
  EXPECT(strstr(wire.frames[0], "\"Hello\"") != NULL, "frame 0 Hello");
  EXPECT(strstr(wire.frames[1], "\"Set\"") != NULL &&
             strstr(wire.frames[1], "\"file\"") != NULL,
         "frame 1 Set.file");
  EXPECT(strcmp(wire.frames[2], "{\"List\":{}}") == 0, "frame 2 List");
  EXPECT(strcmp(wire.frames[3], "{\"Set\":{\"ready\":{\"isReady\":true}}}") == 0,
         "frame 3 Set.ready");
  EXPECT(strstr(wire.frames[4], "\"State\"") != NULL &&
             strstr(wire.frames[4], "\"ignoringOnTheFly\":{\"client\":1}") !=
                 NULL,
         "frame 4 State");
  EXPECT(strcmp(wire.frames[5], "{\"List\":{}}") == 0,
         "frame 5 15s idle liveness probe is List");
  for (size_t fi = 0u; fi < wire.count; ++fi) {
    EXPECT(strstr(wire.frames[fi], "\"Ping\"") == NULL &&
               strstr(wire.frames[fi], "\"Pong\"") == NULL &&
               strstr(wire.frames[fi], "\"Chat\"") == NULL &&
               strstr(wire.frames[fi], "\"Reaction\"") == NULL &&
               strstr(wire.frames[fi], "\"commandId\"") == NULL,
           "live outbound frame %zu violated syncplayWire contract: %s", fi,
           wire.frames[fi]);
  }

  /* A run too wide for its box ends in an ellipsis inside it. */
  static MpxDrawList cut;
  const MpxRect narrow = {40, 40, 90, 24};
  EXPECT(mpx_drawlist_reset(&cut, MPX_TIER_4) == MPX_OK &&
             mpx_draw_glyph_run_ellipsized(
                 &cut, narrow, "A Very Long Cinema Title That Overflows",
                 MPX_COLOR_TEXT_PRIMARY_RGBA8, 20u, MPX_ALIGN_LEFT,
                 0u) == MPX_OK &&
             cut.cmd_count == 1u,
         "ellipsized run");
  const char *cut_text = &cut.text_arena[cut.cmds[0].data.glyph_run.text_offset];
  EXPECT(strstr(cut_text, "\xE2\x80\xA6") != NULL &&
             mpx_measure_text_px(MPX_TIER_4, cut_text, 20u) <= narrow.w,
         "cut to '%s'", cut_text);

  printf("  [PASS] live SyncPlay wire\n");
}

/* Plex apps announce an account and a device as JSON. People are matched by
 * account, and shown by the name the room gave them. */
static void run_roster_tests(void) {
  static MpxApp app;
  LiveWireCapture wire = {0};
  uint8_t io[2048];
  MpxNetHal net = {.ctx = &wire,
                   .http_request = cap_http_unused,
                   .ws_connect = cap_ws_connect,
                   .ws_send = cap_ws_send,
                   .ws_poll = cap_ws_poll,
                   .ws_close = cap_ws_close};
  MpxPlexClient plex;
  EXPECT(mpx_app_init(&app, NULL, 0u) == MPX_OK &&
             mpx_plex_init(&plex, net, (MpxStorageHal){0}, "https://plex.tv",
                           "ps4-1", io, sizeof(io)) == MPX_OK,
         "roster setup");
  strcpy(plex.token, "t");
  plex.account_id = 8u;
  const MpxPlexRoom room = {.code = "r",
                            .users = {{7u, "maya", "Maya"}, {8u, "sam", "Sam"}},
                            .user_count = 2u};
  mpx_plex_apply_room_users(&room, &app, plex.client_id, plex.account_id);
  EXPECT(app.seat_count == 2u && app.local_seat_index == 1u,
         "this account's seat is this console's, not one more (%zu)",
         app.seat_count);
  EXPECT(!app.seats[0].participant.is_present &&
             app.seats[1].participant.is_present,
         "nobody else is here before the room says so");
  EXPECT(mpx_plex_ws_connect(&plex, "r") == MPX_OK, "roster connect");
  char name[256] = "";
  MpxStrSlice hello;
  EXPECT(mpx_json_find_value(mpx_slice_from_cstr(wire.frames[0]), "Hello",
                             &hello) == MPX_OK &&
             mpx_json_find_str(hello, "username", name, sizeof(name)) ==
                 MPX_OK &&
             !strcmp(name, "{\"userID\":\"8\",\"deviceIdentifier\":\"ps4-1\","
                           "\"deviceName\":\"Multiplex\"}"),
         "Hello names the account and device: %s", wire.frames[0]);
  MpxSyncEvent event;
  wire.next_rx =
      "{\"List\":{\"r\":{"
      "\"{\\\"userID\\\":\\\"7\\\",\\\"deviceIdentifier\\\":"
      "\\\"0123456789abcdef0123456789abcdef-android\\\","
      "\\\"deviceName\\\":\\\"Living Room Chromecast HD\\\"}\":"
      "{\"isReady\":true},"
      "\"{\\\"userID\\\":\\\"8\\\",\\\"deviceIdentifier\\\":\\\"ps4-1\\\","
      "\\\"deviceName\\\":\\\"Multiplex\\\"}\":{\"isReady\":false}}}}";
  EXPECT(mpx_plex_ws_poll_room(&plex, &app, 1u, &event) == MPX_ERR_INCOMPLETE,
         "roster frame");
  EXPECT(app.seat_count == 2u && app.seats[0].ready && !app.seats[1].ready &&
             app.seats[0].participant.is_present &&
             app.seats[1].participant.is_present &&
             !strcmp(app.seats[0].display_name, "Maya") &&
             app.local_seat_index == 1u,
         "Plex names update the people already here (%zu seats)",
         app.seat_count);
  wire.next_rx = "{\"Set\":{\"user\":{\"{\\\"userID\\\":\\\"9\\\","
                 "\\\"deviceIdentifier\\\":\\\"x\\\"}\":"
                 "{\"event\":{\"joined\":true}}}}}";
  (void)mpx_plex_ws_poll_room(&plex, &app, 2u, &event);
  EXPECT(app.seat_count == 3u && !strcmp(app.seats[2].display_name, "Viewer") &&
             app.seats[2].participant.plex_user_id == 9u,
         "someone the room did not list never shows as raw JSON: %s",
         app.seats[2].display_name);
  /* Older apps join with the username of someone listed as "Maya". */
  static const struct {
    const char *name;
    size_t seats;
    const char *shown;
  } plain[] = {{"maya_", 3u, "Maya"}, {" M aya", 3u, "Maya"},
               {"mayan", 4u, "mayan"}, {"{\\\"user\\\":1}", 5u, "Viewer"}};
  for (size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); ++i) {
    char joins[128];
    snprintf(joins, sizeof(joins),
             "{\"Set\":{\"user\":{\"%s\":{\"event\":{\"joined\":true}}}}}",
             plain[i].name);
    wire.next_rx = joins;
    (void)mpx_plex_ws_poll_room(&plex, &app, 2u, &event);
    const size_t at = plain[i].seats > 3u ? plain[i].seats - 1u : 0u;
    EXPECT(app.seat_count == plain[i].seats &&
               !strcmp(app.seats[at].display_name, plain[i].shown),
           "%s is %s, not %s", plain[i].name, plain[i].shown,
           app.seats[at].display_name);
  }
  app.seat_count = 3u;
  /* This console reconnected while the server still held its lost connection,
   * so it got an underscore. The old one leaving must not take the seat. */
#define PS4_NAME "{\\\"userID\\\":\\\"8\\\",\\\"deviceIdentifier\\\":\\\"ps4-1\\\"}"
  static const struct {
    const char *frame;
    bool here, ready;
  } devices[] = {
      {"{\"Hello\":{\"username\":\"" PS4_NAME "_\"}}", true, false},
      {"{\"List\":{\"r\":{\"" PS4_NAME "\":{\"isReady\":false},\"" PS4_NAME
       "_\":{\"isReady\":true}}}}",
       true, false},
      {"{\"Set\":{\"user\":{\"" PS4_NAME "\":{\"event\":{\"left\":true}}}}}",
       true, true},
      /* The same person's phone, which joins with a plain name. */
      {"{\"Set\":{\"ready\":{\"username\":\"sam_\",\"isReady\":false}}}", true,
       false},
      {"{\"Set\":{\"user\":{\"sam_\":{\"event\":{\"left\":true}}}}}", true,
       true},
      {"{\"Set\":{\"user\":{\"" PS4_NAME "_\":{\"event\":{\"left\":true}}}}}",
       false, false},
  };
#undef PS4_NAME
  for (size_t i = 0; i < sizeof(devices) / sizeof(devices[0]); ++i) {
    wire.next_rx = devices[i].frame;
    (void)mpx_plex_ws_poll_room(&plex, &app, 3u, &event);
    EXPECT(app.seat_count == 3u && app.local_seat_index == 1u &&
               app.seats[1].participant.is_present == devices[i].here &&
               app.seats[1].ready == devices[i].ready,
           "one seat for a person on two devices, step %zu", i);
  }
  EXPECT(mpx_plex_ws_close(&plex) == MPX_OK, "roster close");
}

typedef struct TestVideoPattern {
  uint8_t y[16 * 16];
  uint8_t u[8 * 8];
  uint8_t v[8 * 8];
} TestVideoPattern;

static MpxStatus test_pull_video(void *ctx, uint64_t pos_ms,
                                 MpxFbVideoFrame *out) {
  const TestVideoPattern *p = (const TestVideoPattern *)ctx;
  (void)pos_ms;
  out->format = MPX_FB_VIDEO_YUV420P;
  out->y_or_rgba = p->y;
  out->u_plane = p->u;
  out->v_plane = p->v;
  out->width = 16u;
  out->height = 16u;
  out->y_stride = 16u;
  out->uv_stride = 8u;
  out->full_range = true;
  out->pts_ms = 1000u;
  return MPX_OK;
}

/* DVD-shaped video: 3:2 in pixels, shown 16:9. Grey rises with the column. */
static MpxStatus test_pull_anamorphic(void *ctx, uint64_t pos_ms,
                                      MpxFbVideoFrame *out) {
  static uint8_t y[12 * 8], uv[6 * 4];
  (void)ctx;
  (void)pos_ms;
  for (size_t i = 0u; i < sizeof(y); ++i) {
    y[i] = (uint8_t)(100u + i % 12u);
  }
  memset(uv, 128, sizeof(uv));
  *out = (MpxFbVideoFrame){.format = MPX_FB_VIDEO_YUV420P,
                           .y_or_rgba = y,
                           .u_plane = uv,
                           .v_plane = uv,
                           .width = 12u,
                           .height = 8u,
                           .y_stride = 12u,
                           .uv_stride = 6u,
                           .aspect_w = 16u,
                           .aspect_h = 9u,
                           .full_range = true};
  return MPX_OK;
}

/* A frame drawn band by band is the same frame. */
static void test_bands(MpxFbRenderer *renderer, const MpxDrawList *list,
                       const char *what) {
  static uint32_t whole[640u * 480u], bands[640u * 480u];
  MpxFbTarget target = {.pixels = whole, .width = 640u, .height = 480u,
                        .stride_px = 640u, .format = MPX_FB_PIX_ARGB8888};
  EXPECT(mpx_fb_render_drawlist(renderer, &target, list) == MPX_OK,
         "%s in one go", what);
  target.pixels = bands;
  for (uint32_t y = 0u; y < 480u; y += 37u) {
    renderer->band_y0 = y;
    renderer->band_y1 = y + 37u < 480u ? y + 37u : 480u;
    EXPECT(mpx_fb_render_drawlist(renderer, &target, list) == MPX_OK,
           "%s band at %u", what, y);
  }
  EXPECT(memcmp(whole, bands, sizeof(whole)) == 0, "%s in bands", what);
  renderer->band_y1 = 481u;
  EXPECT(mpx_fb_render_drawlist(renderer, &target, list) == MPX_ERR_INVALID_ARG,
         "band below the screen");
  renderer->band_y0 = renderer->band_y1 = 0u;
}

static void test_video_shape(MpxFbRenderer *renderer) {
  static uint32_t fb[640u * 480u];
  static MpxDrawList list;
  const MpxFbVideoHook before = renderer->video_hook;
  mpx_fb_renderer_set_video_hook(renderer,
                                 (MpxFbVideoHook){NULL, test_pull_anamorphic});
  EXPECT(mpx_drawlist_reset(&list, MPX_TIER_4) == MPX_OK &&
             mpx_draw_video_plane_full_bleed(&list, 1u, 16u, 9u, 0x000000ffu,
                                             0u) == MPX_OK,
         "video shape drawlist");
  MpxFbTarget target = {fb, 640u, 480u, 640u, MPX_FB_PIX_ARGB8888, false};
  EXPECT(mpx_fb_render_drawlist(renderer, &target, &list) == MPX_OK,
         "video shape render");
  size_t wrong = 0u;
  for (size_t y = 0u; y < 480u; ++y) {
    for (size_t x = 0u; x < 640u; ++x) {
      uint32_t grey = y >= 60u && y < 420u ? 100u + (uint32_t)(x * 12u / 640u)
                                           : 0u;
      wrong += (fb[y * 640u + x] & 0xffu) != grey;
    }
  }
  test_bands(renderer, &list, "video");
  EXPECT(wrong == 0u, "16:9 video fills 640x360 of a 4:3 screen (%zu wrong)",
         wrong);
  mpx_fb_renderer_set_video_hook(renderer, before);
}

/* cjpeg -quality 95 -sample 1x1 */
static const uint8_t jpeg_444[] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01,
    0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43,
    0x00, 0x02, 0x01, 0x01, 0x01, 0x01, 0x01, 0x02, 0x01, 0x01, 0x01, 0x02,
    0x02, 0x02, 0x02, 0x02, 0x04, 0x03, 0x02, 0x02, 0x02, 0x02, 0x05, 0x04,
    0x04, 0x03, 0x04, 0x06, 0x05, 0x06, 0x06, 0x06, 0x05, 0x06, 0x06, 0x06,
    0x07, 0x09, 0x08, 0x06, 0x07, 0x09, 0x07, 0x06, 0x06, 0x08, 0x0b, 0x08,
    0x09, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x06, 0x08, 0x0b, 0x0c, 0x0b, 0x0a,
    0x0c, 0x09, 0x0a, 0x0a, 0x0a, 0xff, 0xdb, 0x00, 0x43, 0x01, 0x02, 0x02,
    0x02, 0x02, 0x02, 0x02, 0x05, 0x03, 0x03, 0x05, 0x0a, 0x07, 0x06, 0x07,
    0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
    0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
    0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
    0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
    0x0a, 0x0a, 0xff, 0xc0, 0x00, 0x11, 0x08, 0x00, 0x08, 0x00, 0x08, 0x03,
    0x01, 0x11, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01, 0xff, 0xc4, 0x00,
    0x1f, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
    0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x10, 0x00,
    0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05, 0x05, 0x04, 0x04, 0x00,
    0x00, 0x01, 0x7d, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21,
    0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81,
    0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24,
    0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25,
    0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a,
    0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56,
    0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a,
    0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86,
    0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
    0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3,
    0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6,
    0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9,
    0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1,
    0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xc4, 0x00,
    0x1f, 0x01, 0x00, 0x03, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
    0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x11, 0x00,
    0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00,
    0x01, 0x02, 0x77, 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31,
    0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08,
    0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15,
    0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18,
    0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39,
    0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55,
    0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
    0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84,
    0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
    0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa,
    0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4,
    0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7,
    0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea,
    0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xda, 0x00,
    0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0xc6,
    0xf8, 0x0b, 0xff, 0x00, 0x04, 0xb3, 0xff, 0x00, 0x53, 0xff, 0x00, 0x14,
    0xe7, 0xa7, 0xfc, 0xb2, 0xaf, 0xa9, 0xfa, 0x44, 0xf8, 0xbd, 0xfc, 0x6f,
    0xde, 0x77, 0xea, 0x69, 0xf4, 0x67, 0xf1, 0xdb, 0xf8, 0x1f, 0xbd, 0xed,
    0xd4, 0xff, 0xd9,
};

/* cjpeg -quality 95 -grayscale -optimize */
static const uint8_t jpeg_gray[] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01,
    0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43,
    0x00, 0x02, 0x01, 0x01, 0x01, 0x01, 0x01, 0x02, 0x01, 0x01, 0x01, 0x02,
    0x02, 0x02, 0x02, 0x02, 0x04, 0x03, 0x02, 0x02, 0x02, 0x02, 0x05, 0x04,
    0x04, 0x03, 0x04, 0x06, 0x05, 0x06, 0x06, 0x06, 0x05, 0x06, 0x06, 0x06,
    0x07, 0x09, 0x08, 0x06, 0x07, 0x09, 0x07, 0x06, 0x06, 0x08, 0x0b, 0x08,
    0x09, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x06, 0x08, 0x0b, 0x0c, 0x0b, 0x0a,
    0x0c, 0x09, 0x0a, 0x0a, 0x0a, 0xff, 0xc0, 0x00, 0x0b, 0x08, 0x00, 0x08,
    0x00, 0x09, 0x01, 0x01, 0x11, 0x00, 0xff, 0xc4, 0x00, 0x15, 0x00, 0x01,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x07, 0x0a, 0xff, 0xc4, 0x00, 0x18, 0x10, 0x00, 0x02,
    0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x0a, 0x45, 0x83, 0xc1, 0xff, 0xda, 0x00, 0x08, 0x01,
    0x01, 0x00, 0x00, 0x3f, 0x00, 0x15, 0x5e, 0xe8, 0x3a, 0xf0, 0xa0, 0xa3,
    0xff, 0xd9,
};

static bool jpeg_pixel(const uint8_t *p, int r, int g, int b) {
  return abs(p[0] - r) <= 3 && abs(p[1] - g) <= 3 && abs(p[2] - b) <= 3 &&
         p[3] == 255;
}

typedef struct Rows {
  uint8_t pixels[33 * 17 * 4];
  unsigned calls;
} Rows;

static MpxStatus take_rows(void *ctx, uint32_t w, uint32_t h, uint32_t y,
                           uint32_t rows, const uint8_t *rgba) {
  Rows *r = ctx;
  if (w != 33 || h != 17 || y != r->calls * 16u || y + rows > h)
    return MPX_ERR_PARSE;
  memcpy(r->pixels + (size_t)y * w * 4u, rgba, (size_t)rows * w * 4u);
  ++r->calls;
  return MPX_OK;
}

static void run_jpeg_tests(void) {
  static MpxJpegWorkspace ws;
  uint8_t pixels[33 * 17 * 4];
  uint32_t w, h;
  EXPECT(sizeof(ws) < 65536, "JPEG workspace fits in 64 KiB");
  EXPECT(mpx_jpeg_decode_rgba(&ws, jpeg_420, sizeof(jpeg_420), pixels, 33, 17,
                              &w, &h) == MPX_OK &&
             w == 33 && h == 17,
         "4:2:0 optimized Huffman tables, restart markers and partial MCUs");
  EXPECT(jpeg_pixel(pixels, 222, 32, 44) &&
             jpeg_pixel(pixels + 4 * (8 * 33 + 16), 23, 194, 56) &&
             jpeg_pixel(pixels + 4 * 32, 40, 60, 211) &&
             jpeg_pixel(pixels + sizeof(pixels) - 4, 245, 231, 70),
         "4:2:0 RGB across restart boundaries and last pixel");
  static Rows whole;
  uint8_t strip[33 * 16 * 4];
  EXPECT(mpx_jpeg_decode_strips(&ws, jpeg_420, sizeof(jpeg_420), 40, 20, strip,
                                sizeof(strip), 0, take_rows, &whole) == MPX_OK &&
             whole.calls == 2 && !memcmp(whole.pixels, pixels, sizeof(pixels)),
         "in strips it is the same picture");
  EXPECT(mpx_jpeg_decode_strips(&ws, jpeg_420, sizeof(jpeg_420), 32, 20, strip,
                                sizeof(strip), 0, take_rows,
                                &whole) == MPX_ERR_BUFFER_TOO_SMALL &&
             mpx_jpeg_decode_strips(&ws, jpeg_420, sizeof(jpeg_420), 40, 20,
                                    strip, sizeof(strip) - 1, 0, take_rows,
                                    &whole) == MPX_ERR_BUFFER_TOO_SMALL &&
             whole.calls == 2,
         "one that is too large, or has no room for a row of blocks, is refused");
  memset(pixels, 0x5a, sizeof(pixels));
  EXPECT(mpx_jpeg_decode_rgba(&ws, jpeg_420, sizeof(jpeg_420), pixels, 16, 17,
                              &w, &h) == MPX_OK &&
             w == 16 && h == 8 &&
             jpeg_pixel(pixels + 4 * (16 * 7 + 7), 222, 32, 44) &&
             jpeg_pixel(pixels + 4 * (16 * 7 + 8), 23, 194, 56) &&
             pixels[16 * 8 * 4] == 0x5a,
         "fit downscaled rows tightly without touching trailing bytes");
  EXPECT(mpx_jpeg_decode_rgba(&ws, jpeg_444, sizeof(jpeg_444), pixels, 33, 17,
                              &w, &h) == MPX_OK &&
             w == 8 && h == 8 && jpeg_pixel(pixels, 18, 9, 212) &&
             jpeg_pixel(pixels + 7 * 4, 228, 8, 70) &&
             jpeg_pixel(pixels + 56 * 4, 18, 226, 210) &&
             jpeg_pixel(pixels + 63 * 4, 229, 226, 69),
         "4:4:4 standard Huffman tables and horizontal/vertical AC gradients");
  EXPECT(mpx_jpeg_decode_rgba(&ws, jpeg_gray, sizeof(jpeg_gray), pixels, 9, 8,
                              &w, &h) == MPX_OK &&
             w == 9 && h == 8 && jpeg_pixel(pixels, 0, 0, 0) &&
             jpeg_pixel(pixels + 4 * 4, 116, 116, 116) &&
             jpeg_pixel(pixels + 8 * 4, 232, 232, 232),
         "grayscale emits equal channels with opaque alpha");
  for (size_t n = 0; n < sizeof(jpeg_420); ++n) {
    EXPECT(mpx_jpeg_decode_rgba(&ws, jpeg_420, n, pixels, 33, 17, &w, &h) ==
                   MPX_ERR_PARSE &&
               !w && !h,
           "reject truncated JPEG at %zu", n);
  }
  uint8_t with_app1[sizeof(jpeg_420) + 10] = {0xff, 0xd8, 0xff, 0xe1, 0, 8,
                                              'E',  'x',  'i',  'f',  0, 0};
  memcpy(with_app1 + 12, jpeg_420 + 2, sizeof(jpeg_420) - 2);
  EXPECT(mpx_jpeg_decode_rgba(&ws, with_app1, sizeof(with_app1), pixels, 33, 1,
                              &w, &h) == MPX_OK &&
             w == 2 && h == 1 && jpeg_pixel(pixels + 4, 23, 194, 56),
         "skip EXIF and fit by height");
  uint8_t bad[sizeof(jpeg_420)];
  memcpy(bad, jpeg_420, sizeof(bad));
  for (size_t i = 1; i < sizeof(bad); ++i) {
    if (bad[i - 1] != 0xff)
      continue;
    if (bad[i] == 0xc0) {
      bad[i] = 0xc2;
      EXPECT(mpx_jpeg_decode_rgba(&ws, bad, sizeof(bad), pixels, 33, 17, &w,
                                  &h) == MPX_ERR_UNSUPPORTED,
             "reject progressive JPEG");
    } else if (bad[i] == 0xd0) {
      bad[i] = 0xd1;
      EXPECT(mpx_jpeg_decode_rgba(&ws, bad, sizeof(bad), pixels, 33, 17, &w,
                                  &h) == MPX_ERR_PARSE,
             "reject out-of-order restart marker");
    } else if (bad[i] == 0xc4 && i + 4 < sizeof(bad)) {
      bad[i + 4] = 3;
      EXPECT(mpx_jpeg_decode_rgba(&ws, bad, sizeof(bad), pixels, 33, 17, &w,
                                  &h) == MPX_ERR_PARSE,
             "reject oversubscribed Huffman table");
    }
    memcpy(bad, jpeg_420, sizeof(bad));
  }
  EXPECT(mpx_jpeg_decode_rgba(&ws, (const uint8_t *)"<svg/>", 6, pixels, 33, 17,
                              &w, &h) == MPX_ERR_PARSE,
         "reject SVG");
  printf("  [PASS] JPEG baseline artwork (%zu bytes workspace)\n", sizeof(ws));
}

#define PIN_SOURCE(machine, provider, id, title)                               \
  "{\\\"machineIdentifier\\\":\\\"" machine "\\\",\\\"providerIdentifier"      \
  "\\\":\\\"" provider "\\\",\\\"directoryID\\\":\\\"" id                      \
  "\\\",\\\"title\\\":\\\"" title "\\\"}"
#define LIB_PIN(id, title)                                                     \
  PIN_SOURCE("haus", "com.plexapp.plugins.library", id, title)

static const char pinned_user[] =
    "{\"settings\":[{\"id\":\"other\",\"value\":\"{}\"},"
    "{\"id\":\"experience\",\"type\":\"json\",\"value\":\"{"
    "\\\"sidebarSettings\\\":{"
    "\\\"pinnedSources\\\":[" LIB_PIN("4", "Anime") "," LIB_PIN("1", "Movies") "," LIB_PIN(
        "2",
        "TV Shows") "," PIN_SOURCE("elsewhere", "com.plexapp.plugins.library",
                                   "3",
                                   "Remote") "," PIN_SOURCE("haus",
                                                            "other.provider",
                                                            "3",
                                                            "Other") "," LIB_PIN("4",
                                                                                 "Duplicate") "]}}\"}]}";
#undef LIB_PIN
#undef PIN_SOURCE

typedef struct {
  const char *user;
  unsigned posts;
  unsigned pages;
} SidebarHttp;

static MpxStatus sidebar_http(void *ctx, const char *method, const char *url,
                              const char *headers, const uint8_t *body,
                              size_t body_len, uint8_t *out, size_t cap,
                              MpxHttpResponse *resp) {
  SidebarHttp *http = ctx;
  const char *payload;
  if (strstr(url, "/api/v2/user")) {
    EXPECT(strstr(headers, "X-Plex-Product: Plex Web\r\n") &&
               strstr(headers, "X-Plex-Token: account\r\n") &&
               !strstr(headers, "X-Plex-Token: server\r\n"),
           "sidebar requests use account token and Plex Web identity");
    if (!strcmp(method, "POST")) {
      ++http->posts;
      EXPECT(body && body_len &&
                 !strcmp(url, "https://clients.plex.tv/api/v2/user/settings?"
                              "sharedSettings=1"),
             "POST to real shared settings endpoint");
      char entries[2048] = {0}, experience[1024] = {0};
      MpxStrSlice entry, sidebar, pins, source;
      bool first = true;
      EXPECT(mpx_json_find_str((MpxStrSlice){(const char *)body, body_len},
                               "value", entries, sizeof(entries)) == MPX_OK,
             "POST has a settings array string");
      MpxStrSlice cursor = mpx_slice_from_cstr(entries);
      EXPECT(mpx_json_array_next(&cursor, &first, &entry) == MPX_OK &&
                 mpx_json_find_str(entry, "value", experience,
                                   sizeof(experience)) == MPX_OK &&
                 mpx_json_find_value(mpx_slice_from_cstr(experience),
                                     "sidebarSettings", &sidebar) == MPX_OK &&
                 mpx_json_find_value(sidebar, "pinnedSources", &pins) ==
                     MPX_OK &&
                 mpx_json_array_next(&pins, &(bool){true}, &source) == MPX_OK,
             "missing sidebar and pins are created");
      if (!strstr(http->user, "sidebarSettings")) {
        bool completed = false;
        EXPECT(mpx_json_find_bool(sidebar, "hasCompletedSetup", &completed) ==
                       MPX_OK &&
                   completed,
               "new sidebar has completed setup");
      }
      if (http->posts == 1)
        EXPECT(strstr(experience, "\"sourceType\":\"movies\"") &&
                   strstr(experience, "\"key\":\"source--movies--haus--"
                                      "com.plexapp.plugins.library--1\""),
               "movie pin uses the Plex Web key");
      if (strstr(http->user, "keep"))
        EXPECT(strstr(experience, "\"keep\":true"),
               "preserve existing settings");
      *resp = (MpxHttpResponse){.status_code = 403, .body_len = 0};
      return MPX_OK;
    }
    EXPECT(!strcmp(url, "https://clients.plex.tv/api/v2/user?"
                        "includeSubscriptions=1&includeProviders=1&"
                        "includeSettings=1&includeSharedSettings=1"),
           "read shared settings from clients.plex.tv");
    if (!http->user)
      return MPX_ERR_TIMEOUT;
    payload = http->user;
  } else if (strstr(url, "/library/sections/")) {
    ++http->pages;
    EXPECT(strstr(headers, "X-Plex-Token: server\r\n"),
           "PMS uses server token");
    payload = strstr(url, "/3/all?")
                  ? "{\"MediaContainer\":{\"size\":0,\"totalSize\":0}}"
                  : "{\"MediaContainer\":{\"totalSize\":1,\"Metadata\":["
                    "{\"ratingKey\":\"11\",\"title\":\"Test\"}]}}";
  } else if (strstr(url, "/library/sections")) {
    payload = "{\"MediaContainer\":{\"Directory\":["
              "{\"key\":\"3\",\"title\":\"Empty\",\"type\":\"movie\","
              "\"updatedAt\":1767139200},"
              "{\"key\":\"1\",\"title\":\"Movies\",\"type\":\"movie\"},"
              "{\"key\":\"2\",\"title\":\"TV Shows\",\"type\":\"show\"},"
              "{\"key\":\"5\",\"title\":\"Docs\",\"type\":\"movie\","
              "\"art\":\"/:/resources/movie-fanart.jpg\",\"updatedAt\":\"17\"},"
              "{\"key\":\"6\",\"title\":\"More\",\"type\":\"show\","
              "\"art\":\"/library/sections/6/art/1\",\"updatedAt\":17},"
              "{\"key\":\"4\",\"title\":\"Anime\",\"type\":\"show\"}]}}";
  } else {
    *resp = (MpxHttpResponse){.status_code = 404, .body_len = 0};
    return MPX_OK;
  }
  size_t n = strlen(payload);
  if (n > cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  memcpy(out, payload, n);
  *resp = (MpxHttpResponse){.status_code = 200, .body_len = n};
  return MPX_OK;
}

static void run_sidebar_tests(void) {
  static MpxApp app;
  static uint8_t io[65536];
  SidebarHttp http = {.user = pinned_user};
  MpxNetHal net = {.ctx = &http, .http_request = sidebar_http};
  MpxPlexClient client;
  EXPECT(mpx_app_init(&app, NULL, 0) == MPX_OK &&
             mpx_plex_init(&client, net, (MpxStorageHal){0}, "https://plex.tv/",
                           "console", io, sizeof(io)) == MPX_OK &&
             mpx_plex_set_endpoints(&client, "https://plex.tv/",
                                    "https://pms.test",
                                    "https://sync.test") == MPX_OK,
         "sidebar client setup");
  strcpy(client.token, "server");
  strcpy(client.account_token, "account");
  strcpy(client.machine_id, "haus");
  MpxPlexPinnedSource pins[3];
  size_t count;
  EXPECT(mpx_plex_fetch_pinned_sources(&client, pins, 3, &count) == MPX_OK &&
             count == 3 && !strcmp(pins[0].directory_id, "4") &&
             !strcmp(pins[1].directory_id, "1") &&
             !strcmp(pins[2].directory_id, "2") &&
             !strcmp(pins[0].title, "Anime"),
         "escaped experience preserves exact pin order");
  static const char *const order[] = {"4", "1", "2", "3", "5", "6"};
  EXPECT(mpx_plex_load_libraries(&client, &app) == MPX_OK &&
             app.library_count == 6 && app.libraries[0].type == MPX_ITEM_SHOW &&
             app.libraries[1].type == MPX_ITEM_MOVIE &&
             !strcmp(app.libraries[0].title, "Anime"),
         "libraries keep their server names and types");
  for (size_t i = 0; i < 6; ++i)
    EXPECT(!strcmp(app.libraries[i].key, order[i]) &&
               app.libraries[i].pinned == (i < 3),
           "pins in the account's order, then the rest in the server's: %zu", i);
  EXPECT(!strcmp(app.libraries[3].art, "/library/sections/3/composite/1767139200") &&
             !strcmp(app.libraries[4].art, "/library/sections/5/composite/17"),
         "a library without a picture of its own has the server's mosaic: %s, %s",
         app.libraries[3].art, app.libraries[4].art);
  EXPECT(!strcmp(app.libraries[5].art, "/library/sections/6/art/1") &&
             app.libraries[0].art[0] == '\0',
         "one with its own keeps that, and one without a date has none");
  http.user = NULL;
  EXPECT(mpx_plex_load_libraries(&client, &app) == MPX_OK &&
             app.library_count == 6 && !strcmp(app.libraries[0].key, "3") &&
             !strcmp(app.libraries[5].key, "4"),
         "settings timeout falls back to the server's order");
  for (size_t i = 0; i < 6; ++i)
    EXPECT(!app.libraries[i].pinned, "with nothing pinned");
  strcpy(pins[0].source_type, "show");
  const char *invalid[] = {
      "{}",
      "{\"settings\":{}}",
      "{\"settings\":[{\"id\":\"experience\",\"value\":\"{}\"}]}",
      "{\"settings\":[{\"id\":\"experience\",\"type\":\"json\",\"value\":\"{}"
      "\"},"
      "{\"id\":\"experience\",\"type\":\"text\",\"value\":\"{}\"}]}",
      "{\"settings\":[{\"id\":\"experience\",\"type\":\"text\",\"value\":\"{}"
      "\"}]}",
      "{\"settings\":[{\"id\":\"experience\",\"type\":\"json\",\"value\":\"{"
      "bad\"}]}"};
  for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
    http.user = invalid[i];
    EXPECT(mpx_plex_toggle_pinned_source(&client, pins, true) ==
                   MPX_ERR_PARSE &&
               !http.posts,
           "never overwrite malformed settings or experience");
  }
  client.account_id = 0u;
  http.user = "{\"id\":8,\"settings\":null}";
  EXPECT(mpx_plex_know_account(&client) == MPX_OK && client.account_id == 8u,
         "the account is known whatever its settings are");
  http.user = "{\"settings\":[]}";
  EXPECT(mpx_plex_know_account(&client) == MPX_OK && client.account_id == 8u,
         "and not asked for again");
  EXPECT(mpx_plex_fetch_pinned_sources(&client, pins, 3, &count) == MPX_OK &&
             count == 0,
         "no experience is an empty sidebar");
  static MpxLoader loader;
  MpxLoaderEvent event;
  mpx_loader_reset(&loader, &app, "https://together.test");
  app.library_count = 6;
  app.panel_depth = 1;
  app.panel[0].kind = MPX_PANEL_LIBRARY;
  app.panel_library = 1; /* Movies */
  MpxInputState accept = {.buttons_pressed = MPX_BTN_ACCEPT};
  EXPECT(mpx_app_tick(&app, &accept, 12) == MPX_OK &&
             app.request.kind == MPX_REQUEST_PIN_LIBRARY && app.request.on,
         "Pin Library asks the account");
  app.request.shown = true;
  EXPECT(mpx_loader_step(&loader, &client, &app, &event) == MPX_OK &&
             http.posts == 1 && !app.libraries[1].pinned &&
             app.request.kind == MPX_REQUEST_NONE && app.panel_depth == 1 &&
             app.message[0],
         "a failed pin write is said, and leaves the menu and panel intact");
  http.user =
      "{\"settings\":[{\"id\":\"experience\",\"type\":\"json\",\"value\":"
      "\"{\\\"keep\\\":true}\"}]}";
  EXPECT(mpx_plex_toggle_pinned_source(&client, pins, true) ==
                 MPX_ERR_PROTOCOL &&
             http.posts == 2,
         "insert missing sidebar in existing experience");
  http.user =
      "{\"settings\":[{\"id\":\"experience\",\"type\":\"json\",\"value\":"
      "\"{\\\"sidebarSettings\\\":{\\\"keep\\\":true}}\"}]}";
  EXPECT(mpx_plex_toggle_pinned_source(&client, pins, true) ==
                 MPX_ERR_PROTOCOL &&
             http.posts == 3,
         "insert pins in existing sidebar");
  client.io_cap = 300;
  EXPECT(mpx_plex_toggle_pinned_source(&client, pins, true) ==
                 MPX_ERR_BUFFER_TOO_SMALL &&
             http.posts == 3,
         "do not POST a truncated envelope");
  printf(
      "  [PASS] Plex sidebar order, fallback and pinning\n");
}

/* 24x10 in color and alpha: every filter, codes of its own, and its bytes cut
 * into three chunks, one of them empty. */
static const uint8_t png_clear[] = {
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x18, 0x00, 0x00, 0x00, 0x0A,
    0x08, 0x06, 0x00, 0x00, 0x00, 0xAE, 0x69, 0x9E, 0x68, 0x00, 0x00, 0x00,
    0x03, 0x74, 0x45, 0x58, 0x74, 0x61, 0x00, 0x62, 0xDC, 0x49, 0xA2, 0x3B,
    0x00, 0x00, 0x00, 0x6E, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0xB5, 0x92,
    0x21, 0x88, 0xC2, 0x60, 0x18, 0x86, 0xDF, 0x3B, 0xCF, 0x31, 0xB6, 0xB2,
    0x30, 0x64, 0x49, 0x14, 0x2E, 0x2C, 0x18, 0x86, 0x45, 0x83, 0x41, 0x0C,
    0x62, 0x11, 0x16, 0x87, 0x49, 0xF0, 0x0B, 0xA6, 0x61, 0x9C, 0x4D, 0xC4,
    0x60, 0x10, 0x34, 0x89, 0x98, 0x56, 0x04, 0x31, 0x2D, 0x18, 0x04, 0xC1,
    0x28, 0xC6, 0xD3, 0x74, 0x61, 0xE1, 0x92, 0x1A, 0x0F, 0xD3, 0xCA, 0xC1,
    0x7D, 0xE7, 0x4D, 0x30, 0xC8, 0x15, 0xBD, 0x1F, 0x1E, 0xDE, 0xFF, 0xE3,
    0xE3, 0xE7, 0x0D, 0xCF, 0x0F, 0xF0, 0x91, 0x20, 0xCA, 0x2A, 0x94, 0x58,
    0x1C, 0x5A, 0x52, 0x47, 0x22, 0x95, 0x86, 0x9E, 0xC9, 0xC1, 0x28, 0x14,
    0x91, 0x2D, 0x9B, 0xC8, 0x5B, 0x15, 0x94, 0x6A, 0x04, 0xD3, 0x4A, 0x39,
    0x53, 0x9B, 0x00, 0x00, 0x00, 0x00, 0x49, 0x44, 0x41, 0x54, 0x35, 0xAF,
    0x06, 0x1E, 0x00, 0x00, 0x00, 0xDC, 0x49, 0x44, 0x41, 0x54, 0xB6, 0x61,
    0x35, 0x1D, 0x54, 0x3B, 0x6D, 0xD4, 0xFB, 0x3D, 0x34, 0xC6, 0x43, 0x38,
    0x13, 0x17, 0x2D, 0x6F, 0x86, 0xEE, 0x72, 0x8E, 0xC1, 0x7A, 0x85, 0xD1,
    0x76, 0x03, 0xD7, 0xDF, 0x61, 0x7A, 0xF0, 0xE1, 0x9D, 0xF6, 0x58, 0x7C,
    0x3D, 0x41, 0x15, 0xB9, 0x20, 0x90, 0x25, 0x68, 0xF2, 0x7F, 0xE4, 0xF3,
    0x4F, 0x01, 0x54, 0x8D, 0x39, 0x32, 0x01, 0x1E, 0x3D, 0x47, 0xA0, 0x2B,
    0x88, 0x4A, 0x81, 0x10, 0x95, 0x20, 0xFC, 0x66, 0x42, 0x78, 0xE4, 0xFC,
    0x72, 0x6E, 0x84, 0xC2, 0x88, 0x21, 0x9B, 0xAB, 0xFB, 0x85, 0x7B, 0xF6,
    0xA4, 0x43, 0xA2, 0x84, 0xAC, 0x52, 0x36, 0x16, 0x27, 0x23, 0xA9, 0x93,
    0x98, 0x4A, 0x13, 0x32, 0x39, 0xD2, 0x0A, 0x45, 0x52, 0xCA, 0x26, 0xD5,
    0xAD, 0x0A, 0x55, 0x6B, 0x44, 0x8E, 0x6D, 0x53, 0xA3, 0xE9, 0x50, 0xA9,
    0xD3, 0xA6, 0x7C, 0xBF, 0x47, 0xD6, 0x78, 0x48, 0xE6, 0xC4, 0xA5, 0xA9,
    0x37, 0x23, 0x77, 0x39, 0xA7, 0xC5, 0x7A, 0x45, 0xDE, 0x76, 0x43, 0x5D,
    0x7F, 0x47, 0xAD, 0x83, 0x4F, 0xA3, 0xD3, 0x9E, 0x06, 0x2C, 0xD9, 0x31,
    0xCE, 0xBF, 0x48, 0xC2, 0x51, 0xBE, 0x9D, 0x75, 0xF9, 0x9E, 0x7D, 0x28,
    0xF9, 0x22, 0xE7, 0xF1, 0x19, 0x41, 0xE5, 0x95, 0x25, 0x2B, 0x2C, 0x44,
    0x0B, 0x05, 0xE9, 0x8C, 0xC1, 0x64, 0x99, 0x3C, 0xD3, 0x65, 0xDE, 0x98,
    0x77, 0xE6, 0x83, 0x39, 0x32, 0x9F, 0x57, 0x22, 0x4B, 0xC2, 0x5F, 0xEF,
    0x43, 0xC9, 0x41, 0x28, 0xEA, 0x56, 0xDE, 0xB7, 0xFF, 0x06, 0x68, 0x6D,
    0xA6, 0xE3, 0xC0, 0xA7, 0x74, 0x29, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45,
    0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
};
/* 5x3 with a palette of four, two pixels a byte, stored as it is. */
static const uint8_t png_palette[] = {
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x03,
    0x04, 0x03, 0x00, 0x00, 0x00, 0xA9, 0x18, 0xD8, 0xCB, 0x00, 0x00, 0x00,
    0x0C, 0x50, 0x4C, 0x54, 0x45, 0xFF, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00,
    0x00, 0xFF, 0x09, 0x09, 0x09, 0x5C, 0x71, 0x7E, 0x86, 0x00, 0x00, 0x00,
    0x02, 0x74, 0x52, 0x4E, 0x53, 0x00, 0x80, 0x9B, 0x2B, 0x4E, 0x18, 0x00,
    0x00, 0x00, 0x17, 0x49, 0x44, 0x41, 0x54, 0x78, 0x01, 0x01, 0x0C, 0x00,
    0xF3, 0xFF, 0x00, 0x01, 0x23, 0x00, 0x00, 0x12, 0x30, 0x10, 0x00, 0x23,
    0x01, 0x20, 0x03, 0xEE, 0x00, 0xBB, 0x3F, 0x74, 0x9A, 0x6A, 0x00, 0x00,
    0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
};

static MpxStatus artwork_http(void *ctx, const char *method, const char *url,
                              const char *headers, const uint8_t *body,
                              size_t body_len, uint8_t *out, size_t cap,
                              MpxHttpResponse *resp) {
  bool xml = *(const bool *)ctx;
  EXPECT(!strcmp(method, "GET") && !body && !body_len &&
             strstr(headers, "X-Plex-Token: test-token\r\n"),
         "authenticated artwork and catalog GETs");
  const char *payload;
  if (strstr(url, "/library/sections/1/all?")) {
    payload =
        xml ? "<?xml version='1.0'?><MediaContainer totalSize='2'>"
              "<Video ratingKey='42' type='movie' title='Test' thumb='/thumb/42' "
              "art='/art/42?a=1&amp;b=2'><Media><Part/></Media></Video>"
              "<Directory ratingKey='43' type='show' title='Second'/></MediaContainer>"
            : "{\"MediaContainer\":{\"totalSize\":2,\"Metadata\":["
              "{\"ratingKey\":\"42\",\"title\":\"Test\",\"thumb\":\"/thumb/"
              "42\","
              "\"art\":\"/art/"
              "42?a=1&b=2\",\"Image\":[{\"type\":\"coverPoster\",\"url\":"
              "\"/thumb/42\"},{\"alt\":\"Test\",\"type\":\"clearLogo\",\"url\":"
              "\"/logo/42\"}]},{\"ratingKey\":\"43\",\"title\":\"Second\"}]}}";
    EXPECT(strstr(url, ",UltraBlurColors,Image&") == NULL,
           "asks where the logos are");
  } else if (strstr(url, "/library/sections")) {
    payload = xml ? "<MediaContainer><Directory type='movie' "
                    "key='1'/></MediaContainer>"
                  : "{\"MediaContainer\":{\"Directory\":[{\"type\":\"movie\","
                    "\"key\":\"1\"}]}}";
  } else if (strstr(url, "format=png")) {
    EXPECT(!strcmp(url, "https://pms.test:32400/photo/:/transcode?width=768&"
                        "height=100&upscale=1&format=png&url=%2Flogo%2F42"),
           "a logo fits in its size and keeps its clear background: %s", url);
    memcpy(out, png_clear, sizeof(png_clear));
    *resp = (MpxHttpResponse){.status_code = 200, .body_len = sizeof(png_clear)};
    return MPX_OK;
  } else if (strstr(url, "/photo/:/transcode?")) {
    /* One that does not fit is asked for once more, with less detail. */
    enum { LESS = 64 };
    if (strstr(url, "%2Fcomposite%2F")) {
      EXPECT(!strcmp(url, "https://pms.test:32400/photo/:/transcode?width=240&"
                          "height=136&minSize=1&upscale=1&format=jpg&blur=100&url="
                          "%2Fplaylists%2F42%2Fcomposite%2F17"),
             "a mosaic behind a page is asked for blurred: %s", url);
      memcpy(out, jpeg_420, LESS);
      *resp = (MpxHttpResponse){.status_code = 200, .body_len = LESS};
      return MPX_OK;
    }
    if (strstr(url, "format=jpg&quality=50&url=")) {
      if (cap < LESS)
        return MPX_ERR_BUFFER_TOO_SMALL;
      memcpy(out, jpeg_420, LESS);
      *resp = (MpxHttpResponse){.status_code = 200, .body_len = LESS};
      return MPX_OK;
    }
    EXPECT(strstr(headers, "Accept: image/jpeg,image/png\r\n") &&
               !strcmp(url,
                       xml ? "https://pms.test:32400/photo/:/"
                             "transcode?width=320&height=180&minSize=1&upscale="
                             "1&format=jpg&url=https%3A%2F%2Fimg.test%2Fa%20b"
                           : "https://pms.test:32400/photo/:/"
                             "transcode?width=320&height=180&minSize=1&upscale="
                             "1&format=jpg&url=%2Fart%2F42%3Fa%3D1%26b%3D2"),
           "PMS transcode URL encodes paths and absolute URLs");
    if (cap < sizeof(jpeg_420))
      return MPX_ERR_BUFFER_TOO_SMALL;
    memcpy(out, jpeg_420, sizeof(jpeg_420));
    *resp = (MpxHttpResponse){.status_code = 200, .body_len = sizeof(jpeg_420)};
    return MPX_OK;
  } else {
    *resp = (MpxHttpResponse){.status_code = 404, .body_len = 0};
    return MPX_OK;
  }
  size_t len = strlen(payload);
  if (len > cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  memcpy(out, payload, len);
  *resp = (MpxHttpResponse){.status_code = 200, .body_len = len};
  return MPX_OK;
}

static void run_artwork_tests(void) {
  for (int i = 0; i < 2; ++i) {
    bool xml = i != 0;
    MpxPlexClient client;
    MpxNetHal net = {.ctx = &xml, .http_request = artwork_http};
    uint8_t io[512], jpg[sizeof(jpeg_420)];
    EXPECT(mpx_plex_init(&client, net, (MpxStorageHal){0},
                             "https://pms.test:32400", "images", io,
                             sizeof(io)) == MPX_OK,
           "artwork setup");
    strcpy(client.token, "test-token");
    client.logos = true;
    MpxCatalogItem items[4] = {0};
    size_t count = 0;
    uint32_t total = 0;
    EXPECT(mpx_plex_fetch_rows(&client, MPX_SOURCE_SERVER,
                               "/library/sections/1/all?type=1", MPX_ITEM_MOVIE,
                               0, 4, items, 4, &count, &total) == MPX_OK,
           "%s rows", xml ? "XML" : "JSON");
    EXPECT(count == 2 && total == 2 &&
               !strcmp(items[0].thumb, "/thumb/42") &&
               !strcmp(items[0].art, "/art/42?a=1&b=2") && !items[1].thumb[0] &&
               !items[1].art[0],
           "optional thumb and art (%s, %zu of %u)", xml ? "XML" : "JSON",
           count, (unsigned)total);
    const char *path = xml ? "https://img.test/a b" : items[0].art;
    size_t len;
    EXPECT(mpx_plex_fetch_artwork(&client, path, MPX_ART_FILLS, 320, 180, jpg,
                                  sizeof(jpg), &len) == MPX_OK &&
               len == sizeof(jpg) && !memcmp(jpg, jpeg_420, len),
           "fetch binary JPEG into caller buffer");
    EXPECT(mpx_plex_fetch_artwork(&client, path, MPX_ART_FILLS, 320, 180, jpg, 1, &len) ==
                   MPX_ERR_BUFFER_TOO_SMALL &&
               len == 0,
           "propagate small buffer");
    EXPECT(mpx_plex_fetch_artwork(&client, path, MPX_ART_FILLS, 320, 180, jpg,
                                  sizeof(jpg) - 1u, &len) == MPX_OK &&
               len == 64u,
           "a picture too long for the buffer comes with less detail");
    EXPECT(mpx_plex_fetch_artwork(&client, "/playlists/42/composite/17",
                                  MPX_ART_BLURRED, 240, 136, jpg, sizeof(jpg),
                                  &len) == MPX_OK,
           "fetch a mosaic as a wash of its colors");
    EXPECT(!strcmp(items[0].logo, xml ? "" : "/logo/42") && !items[1].logo[0],
           "the title's logo among its pictures: %s", items[0].logo);
    EXPECT(mpx_plex_fetch_artwork(&client, "/logo/42", MPX_ART_TITLE, 768, 100, io,
                                  sizeof(io), &len) == MPX_OK &&
               len == sizeof(png_clear),
           "fetch a logo");
  }
  printf("  [PASS] Plex JSON/XML catalog and artwork requests\n");
}

static void run_png_tests(void) {
  uint8_t out[24 * 10 * 4 + 10];
  uint32_t w = 0u, h = 0u;
  EXPECT(mpx_png_decode_rgba(png_clear, sizeof(png_clear), out, sizeof(out), 24u,
                             10u, &w, &h) == MPX_OK &&
             w == 24u && h == 10u,
         "decode a clear picture");
  bool same = true;
  for (uint32_t i = 0u; i < 240u; ++i) {
    const uint32_t x = i % 24u, y = i / 24u;
    const uint8_t want[] = {(uint8_t)(x * 10u), (uint8_t)(y * 20u),
                            (uint8_t)((x ^ y) * 8u), (uint8_t)(x * 11u)};
    same = same && !memcmp(&out[i * 4u], want, 4u);
  }
  EXPECT(same, "every pixel of it, through every filter");
  EXPECT(mpx_png_decode_rgba(png_palette, sizeof(png_palette), out, 3u * 21u,
                             8u, 8u, &w, &h) == MPX_OK &&
             w == 5u && h == 3u && !memcmp(out, "\xFF\0\0\0\0\xFF\0\x80", 8u) &&
             !memcmp(&out[(5u + 2u) * 4u], "\x09\x09\x09\xFF", 4u),
         "decode a palette with clear colors");
  EXPECT(mpx_png_decode_rgba(png_clear, sizeof(png_clear), out, sizeof(out), 23u,
                             10u, &w, &h) == MPX_ERR_CAPACITY &&
             mpx_png_decode_rgba(png_clear, sizeof(png_clear), out,
                                 sizeof(out) - 1u, 24u, 10u, &w,
                                 &h) == MPX_ERR_CAPACITY &&
             mpx_png_decode_rgba(jpeg_420, sizeof(jpeg_420), out, sizeof(out),
                                 24u, 10u, &w, &h) == MPX_ERR_PARSE,
         "refuse one that is too large, or no PNG");
  /* Cut anywhere and with any byte wrong it is refused or drawn, and never read
   * or written past the end. */
  uint8_t bad[sizeof(png_clear)];
  for (size_t n = 0u; n + 16u < sizeof(png_clear); ++n) {
    uint8_t *cut = malloc(n + 1u);
    memcpy(cut, png_clear, n);
    EXPECT(mpx_png_decode_rgba(cut, n, out, sizeof(out), 24u, 10u, &w, &h) !=
               MPX_OK,
           "cut at %zu", n);
    free(cut);
    for (unsigned bit = 0u; bit < 8u; ++bit) {
      memcpy(bad, png_clear, sizeof(bad));
      bad[n] ^= (uint8_t)(1u << bit);
      (void)mpx_png_decode_rgba(bad, sizeof(bad), out, sizeof(out), 24u, 10u, &w,
                                &h);
    }
  }
  printf("  [PASS] PNG with a clear background, a palette, and damaged\n");
}

static MpxStatus info_http(void *ctx, const char *method, const char *url,
                           const char *headers, const uint8_t *body,
                           size_t body_len, uint8_t *out, size_t cap,
                           MpxHttpResponse *resp) {
  (void)method, (void)headers, (void)body, (void)body_len;
  static const char payload[] =
      "{\"MediaContainer\":{\"Metadata\":[{\"ratingKey\":\"42\",\"Media\":["
      "{\"container\":\"mkv\",\"width\":3840,\"height\":2160,"
      "\"videoResolution\":\"4k\",\"videoCodec\":\"h264\",\"bitrate\":8249,"
      "\"audioChannels\":6,\"Part\":[{\"file\":\"/m/A Film.mkv\","
      "\"size\":1503238553,\"duration\":6000000,\"Stream\":["
      "{\"streamType\":1,\"displayTitle\":\"4K\",\"codec\":\"hevc\","
      "\"bitDepth\":10,\"frameRate\":23.976000213623047},"
      "{\"streamType\":2,\"displayTitle\":\"English\",\"channels\":6,"
      "\"bitrate\":640,\"default\":true},{\"streamType\":4},"
      "{\"streamType\":3,\"displayTitle\":\"SRT\",\"forced\":true,"
      "\"hearingImpaired\":false,\"language\":\"English\"},"
      "{\"streamType\":3,\"displayTitle\":\"French (SRT)\",\"codec\":\"srt\","
      "\"language\":\"French\",\"hearingImpaired\":true},"
      "{\"streamType\":3,\"codec\":\"ass\",\"language\":\"German\"}]}]},{\"container\":\"mp4\"}]}]}}";
  EXPECT(strstr(url, "/library/metadata/42?") != NULL, "asks for the item");
  if (sizeof(payload) - 1u > cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  *(int *)ctx += 1;
  memcpy(out, payload, sizeof(payload) - 1u);
  *resp = (MpxHttpResponse){.status_code = 200, .body_len = sizeof(payload) - 1u};
  return MPX_OK;
}

static void run_media_info_tests(void) {
  static const struct {
    const char *label, *value;
    unsigned tracks;
    bool folded;
  } want[] = {
      {"", "Version 1", 0u, false},
      {"Container", "MKV", 0u, false},
      {"Resolution", "4k (3840\xC3\x97" "2160)", 0u, false},
      {"Video codec", "H.264", 0u, false},
      {"Bitrate", "8.2 Mbps", 0u, false},
      {"Audio channels", "6", 0u, false},
      {"File", "/m/A Film.mkv", 0u, false},
      {"Size", "1.4 GB", 0u, false},
      {"Duration", "1h 40m", 0u, false},
      {"", "Video: 4K", 0u, false},
      {"Codec", "HEVC", 0u, false},
      {"Bit depth", "10-bit", 0u, false},
      {"Frame rate", "23.976 fps", 0u, false},
      {"Audio", "1 track", 2u, false},
      {"", "English", 0u, true},
      {" ", "6 \xC2\xB7 640 kbps \xC2\xB7 Default", 0u, true},
      {"Subtitles", "3 languages", 6u, false},
      {"", "SRT", 0u, true},
      {" ", "Forced", 0u, true},
      {"", "French (SRT)", 0u, true},
      {" ", "SRT \xC2\xB7 SDH", 0u, true},
      {"", "Subtitles", 0u, true},
      {" ", "ASS", 0u, true},
      {"", "Version 2", 0u, false},
      {"Container", "MP4", 0u, false}};
  enum { WANT = sizeof(want) / sizeof(want[0]) };
  int asked = 0;
  MpxNetHal net = {.ctx = &asked, .http_request = info_http};
  MpxPlexClient client;
  uint8_t io[2048];
  MpxInfoRow rows[WANT + 4];
  size_t count = 0u;
  EXPECT(mpx_plex_init(&client, net, (MpxStorageHal){0}, "https://pms.test:32400",
                       "info", io, sizeof(io)) == MPX_OK,
         "info setup");
  strcpy(client.token, "test-token");
  EXPECT(mpx_plex_load_info(&client, "42", rows, WANT + 4u, &count) == MPX_OK &&
             count == WANT,
         "%zu rows of media info", count);
  for (size_t i = 0u; i < count && i < WANT; ++i)
    EXPECT(!strcmp(rows[i].label, want[i].label) &&
               !strcmp(rows[i].value, want[i].value) &&
               rows[i].tracks == want[i].tracks && rows[i].folded == want[i].folded,
           "row %zu is '%s' '%s'", i, rows[i].label, rows[i].value);
  EXPECT(mpx_plex_load_info(&client, "42", rows, 3u, &count) == MPX_OK &&
             count == 3u,
         "stops when it is full");
  EXPECT(mpx_plex_load_info(&client, "../42", rows, 3u, &count) ==
                 MPX_ERR_INVALID_ARG &&
             asked == 2,
         "only a rating key");
  printf("  [PASS] Get Info of every version, file and stream\n");
}

static MpxStatus filter_http(void *ctx, const char *method, const char *url,
                             const char *headers, const uint8_t *body,
                             size_t body_len, uint8_t *out, size_t cap,
                             MpxHttpResponse *resp) {
  (void)method, (void)headers, (void)body, (void)body_len;
  const bool pages = *(const bool *)ctx;
  int n;
  if (strstr(url, "includeMeta=1")) {
    n = snprintf(
        (char *)out, cap,
        "{\"MediaContainer\":{\"size\":0,\"Meta\":{\"Type\":["
        "{\"type\":\"folder\"},{\"type\":\"movie\",\"Filter\":["
        "{\"filter\":\"year\",\"filterType\":\"integer\",\"title\":\"Year\","
        "\"key\":\"/library/sections/1/year?type=1\"},"
        "{\"filter\":\"bad&name\",\"filterType\":\"boolean\",\"title\":\"X\"},"
        "{\"filter\":\"hdr\",\"filterType\":\"boolean\",\"title\":\"HDR\"}"
        "]}]}}}");
  } else {
    unsigned from = 0u, size = 0u;
    (void)sscanf(strstr(url, "Container-Start="), "Container-Start=%u", &from);
    (void)sscanf(strstr(url, "Container-Size="), "Container-Size=%u", &size);
    if (!pages) {
      from = 0u;
      size = 10u;
    }
    n = snprintf((char *)out, cap, "{\"MediaContainer\":{%s\"Directory\":[",
                 pages ? "\"totalSize\":10," : "\"size\":10,");
    for (unsigned i = from; i < from + size && i < 10u; ++i)
      n += snprintf((char *)out + n, cap - (size_t)n,
                    "%s{\"key\":\"gb/%u\",\"title\":\"Value %u\"}",
                    i > from ? "," : "", i, i);
    n += snprintf((char *)out + n, cap - (size_t)n, "]}}");
  }
  *resp = (MpxHttpResponse){.status_code = 200, .body_len = (size_t)n};
  return MPX_OK;
}

static void run_filter_tests(void) {
  for (int p = 0; p < 2; ++p) {
    bool pages = p == 0;
    MpxNetHal net = {.ctx = &pages, .http_request = filter_http};
    MpxPlexClient client;
    uint8_t io[2048];
    MpxFilter filters[8];
    size_t count = 0u;
    EXPECT(mpx_plex_init(&client, net, (MpxStorageHal){0},
                         "https://pms.test:32400", "filters", io,
                         sizeof(io)) == MPX_OK,
           "filter setup");
    strcpy(client.token, "test-token");
    EXPECT(mpx_plex_load_filters(&client, "1", MPX_ITEM_MOVIE, filters, 8u,
                                 &count) == MPX_OK &&
               count == 2u && !strcmp(filters[0].name, "year") &&
               !filters[0].flag && !strcmp(filters[1].title, "HDR") &&
               filters[1].flag,
           "filters of the right type with usable names, %zu", count);
    EXPECT(mpx_plex_load_filters(&client, "1", MPX_ITEM_SHOW, filters, 8u,
                                 &count) == MPX_ERR_NOT_FOUND,
           "none are named for shows");
    for (uint32_t start = 0u; start < 10u; start += 4u) {
      MpxFilterValue values[4];
      uint32_t total = 0u;
      const size_t want = start == 8u ? 2u : 4u;
      EXPECT(mpx_plex_load_values(&client, &filters[0], start, values, 4u, &count,
                                  &total) == MPX_OK &&
                 count == want && total == 10u,
             "values from %u: %zu of %u, pages %d", (unsigned)start, count,
             (unsigned)total, pages);
      char title[24], key[24];
      snprintf(title, sizeof(title), "Value %u", (unsigned)start);
      snprintf(key, sizeof(key), "gb%%2F%u", (unsigned)start);
      EXPECT(!strcmp(values[0].title, title) && !strcmp(values[0].key, key),
             "'%s' '%s' comes first", values[0].title, values[0].key);
    }
  }
  printf("  [PASS] Filters of a library, their values with and without pages\n");
}

static MpxStatus music_http(void *ctx, const char *method, const char *url,
                            const char *headers, const uint8_t *body,
                            size_t body_len, uint8_t *out, size_t cap,
                            MpxHttpResponse *resp) {
  (void)ctx, (void)method, (void)headers, (void)body, (void)body_len;
  static const char track[] =
      "{\"ratingKey\":\"403\",\"type\":\"track\",\"title\":\"Third\","
      "\"index\":7,\"parentIndex\":2,\"duration\":185000,\"viewOffset\":90000,\"viewCount\":3,"
      "\"parentRatingKey\":\"402\",\"parentTitle\":\"Signals\","
      "\"grandparentRatingKey\":\"401\",\"grandparentTitle\":\"Band\","
      "\"parentThumb\":\"/cover\"}";
  static const char album[] =
      "{\"ratingKey\":\"402\",\"type\":\"album\",\"title\":\"Signals\","
      "\"parentRatingKey\":\"401\",\"parentTitle\":\"Band\",\"year\":2024,"
      "\"leafCount\":12,\"thumb\":\"/cover\"}";
  int n;
  if (strstr(url, "/hubs/search?"))
    n = snprintf((char *)out, cap,
                 "{\"MediaContainer\":{\"Hub\":["
                 "{\"type\":\"track\",\"Metadata\":[%s]},"
                 "{\"type\":\"movie\",\"Metadata\":[{\"ratingKey\":\"1\","
                 "\"type\":\"movie\",\"title\":\"Film\"}]},"
                 "{\"type\":\"album\",\"Metadata\":[%s]}]}}",
                 track, album);
  else
    n = snprintf((char *)out, cap,
                 "{\"MediaContainer\":{\"totalSize\":3,\"Metadata\":[%s,%s,"
                 "{\"ratingKey\":\"9\",\"type\":\"playlist\","
                 "\"playlistType\":\"audio\",\"title\":\"Drive\"}]}}",
                 track, album);
  *resp = (MpxHttpResponse){.status_code = 200, .body_len = (size_t)n};
  return MPX_OK;
}

static void run_music_tests(void) {
  static MpxApp app;
  MpxNetHal net = {.http_request = music_http};
  MpxPlexClient client;
  uint8_t io[4096];
  MpxCatalogItem rows[3];
  size_t count = 0u;
  uint32_t total = 0u;
  EXPECT(mpx_plex_init(&client, net, (MpxStorageHal){0}, "https://pms.test:32400",
                       "music", io, sizeof(io)) == MPX_OK,
         "music setup");
  strcpy(client.token, "test-token");
  EXPECT(mpx_plex_fetch_rows(&client, MPX_SOURCE_SERVER, "/x", MPX_ITEM_UNKNOWN,
                             0u, 3u, rows, 3u, &count, &total) == MPX_OK &&
             count == 3u,
         "%zu rows", count);
  const MpxCatalogItem *song = &rows[0], *album = &rows[1];
  EXPECT(song->type == MPX_ITEM_TRACK && song->kind == MPX_MEDIA_MUSIC &&
             song->episode == 7u && !song->watched &&
             !strcmp(song->show_title, "Band") &&
             !strcmp(song->subtitle, "Signals") &&
             !strcmp(song->metadata, "Band \xC2\xB7 Signals \xC2\xB7 3:05") &&
             !strcmp(song->parent_key, "402") && !strcmp(song->show_key, "401") &&
             !strcmp(song->thumb, "/cover"),
         "a track: '%s' on '%s', '%s'", song->title, song->subtitle,
         song->metadata);
  EXPECT(album->type == MPX_ITEM_ALBUM &&
             !strcmp(album->metadata,
                     "Band \xC2\xB7 2024 \xC2\xB7 12 tracks") &&
             !strcmp(album->subtitle, "Band") && !strcmp(album->show_key, "401"),
         "an album: '%s'", album->metadata);
  EXPECT(rows[2].type == MPX_ITEM_PLAYLIST && rows[2].kind == MPX_MEDIA_MUSIC,
         "a playlist of songs is known by what it holds");
  EXPECT(song->view_offset_ms == 0u && song->progress_pct == 0u,
         "a short song starts from the beginning");
  strcpy(app.query, "s");
  EXPECT(mpx_plex_search(&client, &app) == MPX_OK && app.shelf_count == 2u &&
             !strcmp(app.shelves[1].list.heading, "Music") &&
             app.shelves[1].list.total == 2u &&
             app.shelves[1].items[0].type == MPX_ITEM_ALBUM &&
             app.shelves[1].items[1].type == MPX_ITEM_TRACK &&
             app.shelves[1].items[1].slot == 2u,
         "a search has one row of music, albums before tracks");
  printf("  [PASS] Tracks, albums, playlists of songs and music in a search\n");
}

static void run_artwork_pool_tests(void) {
  static uint8_t pool[2 * 1024 * 1024], rgba[320 * 180 * 4];
  MpxFbRenderer renderer;
  for (unsigned sd = 0; sd <= 1; ++sd) {
    mpx_fb_renderer_init(&renderer, pool, sizeof(pool) >> sd);
    for (uint32_t i = 0; i <= 12; ++i) {
      uint16_t w = i ? (sd ? 96 : 128) : (sd ? 240 : 320);
      uint16_t h = i ? (sd ? 144 : 192) : (sd ? 136 : 180);
      rgba[0] = (uint8_t)i;
      EXPECT(mpx_fb_upload_texture(&renderer, i + 1, w, h, rgba,
                                   sizeof(rgba)) == MPX_OK &&
                 renderer.textures[i].width == w &&
                 renderer.textures[i].height == h,
             "store hero and twelve posters at full size");
    }
    EXPECT(mpx_fb_destroy_texture(&renderer, 1) == MPX_OK &&
               pool[renderer.textures[12].pool_offset] == 12 &&
               renderer.textures[1].pool_offset == 0,
           "compact on destroy");
    EXPECT(mpx_fb_upload_texture(&renderer, 2, 1, 1, rgba, 4) == MPX_OK &&
               pool[renderer.textures[2].pool_offset] == 2 &&
               pool[renderer.textures[12].pool_offset] == 12,
           "replacing a texture preserves its neighbors");
  }
}

/* Clear, half clear and solid pixels at their own size, as a logo is drawn. */
static void run_clear_texture_test(void) {
  static MpxDrawList list;
  static uint32_t fb[1280u * 720u];
  static uint8_t pool[64u * 16u * 4u], rgba[64u * 16u * 4u];
  MpxFbRenderer renderer;
  for (size_t i = 0u; i < 64u * 16u; ++i) {
    const uint8_t px[] = {200u, 100u, 0u,
                          i % 64u < 20u   ? 0u
                          : i % 64u < 40u ? 128u
                                          : 255u};
    memcpy(&rgba[i * 4u], px, 4u);
  }
  mpx_fb_renderer_init(&renderer, pool, sizeof(pool));
  MpxFbTarget target = {fb, 1280u, 720u, 1280u, MPX_FB_PIX_ARGB8888, true};
  EXPECT(mpx_fb_upload_texture(&renderer, 7u, 64u, 16u, rgba, sizeof(rgba)) ==
                 MPX_OK &&
             mpx_drawlist_reset(&list, MPX_TIER_3) == MPX_OK &&
             mpx_draw_round_rect(&list, (MpxRect){100, 100, 200, 100},
                                 UINT32_C(0x102030FF), UINT32_C(0x102030FF), 0u, 0u,
                                 0u, 0u) == MPX_OK &&
             mpx_draw_texture_quad_rounded(&list, (MpxRect){120, 120, 64, 16}, 7u,
                                           UINT32_C(0xFFFFFFFF), 0u, 1u) ==
                 MPX_OK &&
             mpx_fb_render_drawlist(&renderer, &target, &list) == MPX_OK,
         "draw a clear texture");
  const uint32_t *row = &fb[1280u * 128u + 120u];
  const uint32_t half = row[30];
  EXPECT((row[5] & 0xFFFFFFu) == 0x102030u && (row[50] & 0xFFFFFFu) == 0xC86400u,
         "what is clear shows the page and what is solid hides it: %06X %06X",
         (unsigned)(row[5] & 0xFFFFFFu), (unsigned)(row[50] & 0xFFFFFFu));
  EXPECT((half >> 16 & 0xFFu) - 107u < 4u && (half >> 8 & 0xFFu) - 65u < 4u &&
             (half & 0xFFu) - 22u < 4u,
         "half of each in between: %06X", (unsigned)(half & 0xFFFFFFu));
}

static void run_fb_render_tests(void) {
  run_clear_texture_test();
  static MpxApp app;
  static MpxDrawList list;
  static uint32_t fb[640u * 480u];
  static uint8_t tex_pool[MPX_FB_MAX_TEXTURES * 64u * 64u * 4u];
  static MpxFbRenderer renderer;
  static TestVideoPattern vpat;

  /* Bright teal YUV420p frame: Y=180, U=210, V=40 -> strong green/blue */
  memset(vpat.y, 180, sizeof(vpat.y));
  memset(vpat.u, 210, sizeof(vpat.u));
  memset(vpat.v, 40, sizeof(vpat.v));

  mpx_fb_renderer_init(&renderer, tex_pool, sizeof(tex_pool));

  /* Upload a 4x4 magenta test texture and verify overwrite/destroy */
  uint8_t tex4x4[4u * 4u * 4u];
  for (size_t i = 0u; i < 16u; ++i) {
    tex4x4[i * 4u + 0u] = 240u;
    tex4x4[i * 4u + 1u] = 40u;
    tex4x4[i * 4u + 2u] = 200u;
    tex4x4[i * 4u + 3u] = 255u;
  }
  EXPECT(mpx_fb_upload_texture(&renderer, 101u, 4u, 4u, tex4x4,
                               sizeof(tex4x4) - 1u) == MPX_ERR_INVALID_ARG,
         "fb upload rejects truncated RGBA");
  EXPECT(mpx_fb_upload_texture(&renderer, 101u, 4u, 4u, tex4x4,
                               sizeof(tex4x4)) == MPX_OK,
         "fb upload accepts valid RGBA");

  MpxAppConfig cfg = {"fb-test", "fb-test-dev", MPX_TIER_4,
                      UINT64_C(32) * 1024u * 1024u, MPX_PAD_XBOX, false};
  EXPECT(mpx_app_init(&app, &cfg, 1000u) == MPX_OK, "fb app init");
  EXPECT(mpx_app_seed_demo(&app) == MPX_OK, "fb app seed demo");
  const MpxInputState down = {.buttons_pressed = MPX_BTN_DOWN};
  EXPECT(mpx_app_tick(&app, &down, 1016u) == MPX_OK, "fb go to the posters");
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "fb render home list");

  MpxFbTarget target = {fb, 640u, 480u, 640u, MPX_FB_PIX_ARGB8888, true};
  EXPECT(mpx_fb_render_drawlist(&renderer, &target, &list) == MPX_OK,
         "fb render Home drawlist");
  EXPECT(renderer.glyphs_rendered > 20u && renderer.cmds_rendered > 10u,
         "fb renderer drew real Inter glyphs and drawlist primitives");

  test_bands(&renderer, &list, "Home");

  size_t non_bg = 0u;
  size_t magenta_hits = 0u;
  uint32_t bg_px = fb[0];
  for (size_t i = 0u; i < 640u * 480u; ++i) {
    if (fb[i] != bg_px) {
      non_bg++;
    }
    uint8_t r = (uint8_t)((fb[i] >> 16) & 0xFFu);
    uint8_t g = (uint8_t)((fb[i] >> 8) & 0xFFu);
    uint8_t b = (uint8_t)(fb[i] & 0xFFu);
    if (r > 200u && g < 80u && b > 160u) {
      magenta_hits++;
    }
  }
  EXPECT(non_bg > 80000u, "fb Home frame covers >80k non-background pixels");
  EXPECT(magenta_hits > 1000u,
         "fb uploaded RGBA texture 101 painted into poster quad");

  /* Video plane with live YUV420p decoder hook in the player */
  MpxFbVideoHook vhook = {&vpat, test_pull_video};
  mpx_fb_renderer_set_video_hook(&renderer, vhook);
  EXPECT(mpx_app_set_screen(&app, MPX_SCREEN_PLAYER) == MPX_OK, "fb player");
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "fb player drawlist");
  target.format = MPX_FB_PIX_PS2_ABGR8888;
  EXPECT(mpx_fb_render_drawlist(&renderer, &target, &list) == MPX_OK,
         "fb render player drawlist with PS2 CT32 format");
  EXPECT(renderer.video_planes_rendered == 1u, "fb rendered 1 video plane");

  size_t teal_hits = 0u;
  for (size_t i = 0u; i < 640u * 480u; ++i) {
    uint8_t r = (uint8_t)(fb[i] & 0xFFu);
    uint8_t g = (uint8_t)((fb[i] >> 8) & 0xFFu);
    uint8_t b = (uint8_t)((fb[i] >> 16) & 0xFFu);
    uint8_t a_gs = (uint8_t)((fb[i] >> 24) & 0xFFu);
    EXPECT(a_gs <= 0x80u, "PS2 CT32 alpha stays in [0..0x80]");
    if (r < 90u && g > 150u && b > 200u) {
      teal_hits++;
    }
  }
  EXPECT(teal_hits > 20000u,
         "fb YUV420p video frame converted & blitted into VIDEO_PLANE");
  test_video_shape(&renderer);
  EXPECT(mpx_fb_destroy_texture(&renderer, 101u) == MPX_OK, "fb destroy tex");
  EXPECT(mpx_fb_destroy_texture(&renderer, 101u) == MPX_ERR_NOT_FOUND,
         "fb double destroy tex returns NOT_FOUND");

  /* Clipped peeking card must respect v0_q12..v1_q12 (never squash the full
   * poster vertically into the visible strip), and mismatched aspect ratios
   * must crop via object-fit:cover instead of stretching. */
  uint8_t split_tex[8u * 12u * 4u];
  for (size_t y = 0u; y < 12u; ++y) {
    for (size_t x = 0u; x < 8u; ++x) {
      uint8_t *p = &split_tex[(y * 8u + x) * 4u];
      bool top_half = y < 6u;
      bool center_x = x >= 2u && x < 6u;
      p[0] = top_half ? (center_x ? 250u : 20u) : 10u;
      p[1] = top_half ? 20u : 240u;
      p[2] = top_half ? 20u : 20u;
      p[3] = 255u;
    }
  }
  EXPECT(mpx_fb_upload_texture(&renderer, 202u, 8u, 12u, split_tex,
                               sizeof(split_tex)) == MPX_OK,
         "fb upload split aspect test texture");
  EXPECT(mpx_drawlist_reset(&list, MPX_TIER_4) == MPX_OK, "reset clip list");
  /* Card at bottom of safe_rect (y=416..456, 40px visible of a 120px card). */
  MpxRect peek_card = {100, 416, 80, 120};
  EXPECT(mpx_draw_texture_quad_rounded(&list, peek_card, 202u, 0xFFFFFFFFu, 0u,
                                       1u) == MPX_OK,
         "emit clipped bottom peeking card");
  target.format = MPX_FB_PIX_ARGB8888;
  EXPECT(mpx_fb_render_drawlist(&renderer, &target, &list) == MPX_OK,
         "render clipped peeking card");
  /* Every pixel in the visible top-third strip must be red (top half), never
   * green (bottom half). */
  for (int32_t y = 420; y < 452; ++y) {
    uint32_t px = fb[(size_t)y * 640u + 140u];
    uint8_t r = (uint8_t)((px >> 16) & 0xFFu);
    uint8_t g = (uint8_t)((px >> 8) & 0xFFu);
    EXPECT(r > 200u && g < 60u,
           "clipped peek card row %d squashed bottom half (r=%u g=%u)", y, r, g);
  }
  /* Wide 16:4 texture drawn into a 40x40 square must cover-crop left/right
   * green bars and show only the central red band. */
  uint8_t wide_tex[16u * 4u * 4u];
  for (size_t y = 0u; y < 4u; ++y) {
    for (size_t x = 0u; x < 16u; ++x) {
      uint8_t *p = &wide_tex[(y * 16u + x) * 4u];
      bool mid = x >= 6u && x < 10u;
      p[0] = mid ? 240u : 10u;
      p[1] = mid ? 20u : 230u;
      p[2] = 20u;
      p[3] = 255u;
    }
  }
  EXPECT(mpx_fb_upload_texture(&renderer, 203u, 16u, 4u, wide_tex,
                               sizeof(wide_tex)) == MPX_OK,
         "fb upload wide cover test texture");
  EXPECT(mpx_drawlist_reset(&list, MPX_TIER_4) == MPX_OK, "reset cover list");
  MpxRect sq_card = {100, 100, 40, 40};
  EXPECT(mpx_draw_texture_quad_rounded(&list, sq_card, 203u, 0xFFFFFFFFu, 0u,
                                       1u) == MPX_OK,
         "emit cover square card");
  EXPECT(mpx_fb_render_drawlist(&renderer, &target, &list) == MPX_OK,
         "render cover square card");
  uint32_t left_px = fb[120u * 640u + 104u];
  uint32_t right_px = fb[120u * 640u + 135u];
  EXPECT(((left_px >> 16) & 0xFFu) > 200u && ((left_px >> 8) & 0xFFu) < 60u &&
             ((right_px >> 16) & 0xFFu) > 200u &&
             ((right_px >> 8) & 0xFFu) < 60u,
         "wide texture into square must cover-crop edges (left=%08x right=%08x)",
         left_px, right_px);
  EXPECT(mpx_fb_destroy_texture(&renderer, 202u) == MPX_OK, "destroy 202");
  EXPECT(mpx_fb_destroy_texture(&renderer, 203u) == MPX_OK, "destroy 203");
  printf("  [PASS] mpx_fb_render (zero-malloc C11 rasterizer: Inter glyphs, "
         "uploaded textures, cover+clip UVs, YUV420p VIDEO_PLANE, ARGB8/PS2 CT32)\n");
}

int main(int argc, char **argv) {
  const char *vectors_path =
      argc > 1 ? argv[1] : "spec/conformance/syncplay.vectors.json";
  const char *room_path =
      argc > 2 ? argv[2] : "spec/conformance/room.vectors.json";
  const char *parity_path =
      argc > 3 ? argv[3] : "spec/conformance/parity.contract.json";

  char *raw = NULL, *room_raw = NULL, *parity_raw = NULL;
  size_t raw_len = 0, room_len = 0, parity_len = 0;
  if (!read_file_all(vectors_path, &raw, &raw_len) ||
      !read_file_all(room_path, &room_raw, &room_len) ||
      !read_file_all(parity_path, &parity_raw, &parity_len)) {
    fprintf(stderr, "FATAL: failed to read %s, %s or %s\n", vectors_path,
            room_path, parity_path);
    return 1;
  }

  printf("Running mpx-core C11 conformance & draw-list suite (%s)\n",
         vectors_path);
  JsonCursor root = {raw, raw + raw_len};
  run_syncplay_vectors(root);
  run_leader_vectors(root);
  run_room_vectors((JsonCursor){room_raw, room_raw + room_len});
  run_format_vectors((JsonCursor){parity_raw, parity_raw + parity_len});
  run_drawlist_and_layout_tests();
  run_perf_json_test();
  run_http_and_extractors_tests();
  run_hls_tests();
  run_atlas_tests();
  run_cjk_tests();
  run_alphabet_tests();
  run_live_parity_tests();
  run_roster_tests();
  run_jpeg_tests();
  run_png_tests();
  run_filter_tests();
  run_music_tests();
  run_media_info_tests();
  run_sidebar_tests();
  run_artwork_tests();
  run_artwork_pool_tests();
  run_fb_render_tests();

  free(raw);
  free(room_raw);
  free(parity_raw);

  size_t total_static_core = sizeof(MpxSyncState) +
                             sizeof(MpxDrawList) + sizeof(MpxPerfFrame) +
                             sizeof(MpxPlatformHal) + sizeof(MpxHttpParser) +
                             sizeof(MpxHlsSegmentRing) + sizeof(MpxApp);
  printf("\n=== mpx-core C11 Struct Footprint Stats ===\n");
  printf("  sizeof(MpxSyncState)      = %zu bytes\n", sizeof(MpxSyncState));
  printf("  sizeof(MpxDrawCmd)        = %zu bytes\n", sizeof(MpxDrawCmd));
  printf("  sizeof(MpxDrawList)       = %zu bytes (%d cmds + %dB text arena)\n",
         sizeof(MpxDrawList), MPX_DRAWLIST_MAX_CMDS, MPX_DRAWLIST_TEXT_ARENA);
  printf("  sizeof(MpxHttpParser)     = %zu bytes\n", sizeof(MpxHttpParser));
  printf("  sizeof(MpxHlsSegmentRing) = %zu bytes (%d segments)\n",
         sizeof(MpxHlsSegmentRing), MPX_HLS_MAX_SEGMENTS);
  printf("  sizeof(MpxApp)            = %zu bytes\n", sizeof(MpxApp));
  printf("  sizeof(MpxPerfFrame)      = %zu bytes\n", sizeof(MpxPerfFrame));
  printf("  sizeof(MpxPlatformHal)    = %zu bytes\n", sizeof(MpxPlatformHal));
  printf("  App + DrawList runtime    = %zu bytes (%.2f KiB / 24576 KiB GC MEM1)\n",
         sizeof(MpxApp) + sizeof(MpxDrawList),
         (double)(sizeof(MpxApp) + sizeof(MpxDrawList)) / 1024.0);
  (void)total_static_core;

  if (g_failures != 0) {
    fprintf(stderr, "\nFAILED with %d assertion failure(s).\n", g_failures);
    return 1;
  }
  printf("\nALL mpx-core C11 TESTS PASSED.\n");
  return 0;
}
