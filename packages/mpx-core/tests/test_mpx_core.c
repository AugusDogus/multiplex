#include "mpx_app.h"
#include "mpx_core.h"
#include "mpx_fb_render.h"
#include "mpx_font_atlas.h"
#include "mpx_hal.h"
#include "mpx_hls.h"
#include "mpx_http.h"
#include "mpx_plex.h"
#include "mpx_jpeg.h"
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
  EXPECT(count == 11u, "expected all 11 v2.1.0 syncplay vectors, got %zu",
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
  EXPECT(count > 0u, "expected at least one leader vector");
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
  EXPECT(t4.posters_visible_tenths ==
             (uint8_t)(mpx_tier4_caps.posters_per_shelf_x2 * 5u),
         "Tier 4 4.5 posters per shelf");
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

  /* Emit all 6 UI primitives across all 5 media kinds on Tier 4, Tier 3, Tier 2 */
  static MpxDrawList list;
  const MpxTier tiers[3] = {MPX_TIER_4, MPX_TIER_3, MPX_TIER_2};
  const MpxMediaKind kinds[5] = {MPX_MEDIA_MOVIE, MPX_MEDIA_TV,
                                 MPX_MEDIA_LIVE_TV, MPX_MEDIA_MUSIC,
                                 MPX_MEDIA_PHOTO};

  MpxParticipant parts[2] = {
      {100u, "gc-livingroom", false, true},
      {200u, "rune-desk", true, true},
  };

  size_t total_cmds_validated = 0;
  for (size_t ti = 0; ti < 3; ++ti) {
    for (size_t ki = 0; ki < 5; ++ki) {
      EXPECT(mpx_drawlist_reset(&list, tiers[ti]) == MPX_OK, "reset drawlist");

      MpxHeroSpec hero = {kinds[ki], "Multiplex Feature", "4K HDR | Watch Together",
                          "Play", 1001u, true};
      EXPECT(mpx_ui_emit_hero(&list, &hero, 0u) == MPX_OK, "emit hero");

      MpxTileSpec tiles[6] = {
          {kinds[ki], "Item 1", "2026", 1u, 35u, true},
          {kinds[ki], "Item 2", "2025", 2u, 0u, false},
          {kinds[ki], "Item 3", "2024", 3u, 80u, false},
          {kinds[ki], "Item 4", "2023", 4u, 10u, false},
          {kinds[ki], "Item 5 (Peek)", "2022", 5u, 50u, false},
          {kinds[ki], "Item 6 (Off)", "2021", 6u, 0u, false},
      };
      MpxShelfSpec shelf = {kinds[ki], "Continue Watching", tiles, 6u, 210, 0,
                            0, MPX_Q16_ONE};
      EXPECT(mpx_ui_emit_shelf(&list, &shelf, 4u) == MPX_OK, "emit shelf");

      const char *opts[3] = {"Direct Play", "HLS 8 Mbps", "Subtitles: ASS"};
      MpxSheetSpec sheet = {kinds[ki], "Playback Options", opts, 3u, 0u};
      EXPECT(mpx_ui_emit_sheet(&list, &sheet, 10u) == MPX_OK, "emit sheet");

      MpxTransportSpec transport = {kinds[ki], "Now Playing", NULL, 60000u,
                                    180000u, false, 0u};
      EXPECT(mpx_ui_emit_transport(&list, &transport, 14u) == MPX_OK,
             "emit transport");

      MpxRoomSpec room = {kinds[ki], "Watch Together", parts, 2u, 14, true};
      EXPECT(mpx_ui_emit_room(&list, &room, 20u) == MPX_OK, "emit room");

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
  }

  printf("  [PASS] drawlist + 6 primitives x 5 media kinds x 3 tiers (%zu cmds "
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

static void run_atlas_tests(void) {
  const uint8_t hd[] = {14, 18, 20, 22, 24, 28, 36, 40, 56, 58};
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
             450u * 1024u,
         "atlas and metrics fit within 450 KiB");

  /* The play triangle is whole, mirrored about its axis, and sits level with
   * the capitals beside it on every face. */
  const uint8_t crt[] = {14, 18, 28};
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

static bool has_room_label(const MpxDrawList *list, const char *text) {
  for (size_t i = 0; i < list->cmd_count; ++i) {
    const MpxDrawCmd *c = &list->cmds[i];
    if (c->type == MPX_DRAW_GLYPH_RUN &&
        strcmp(list->text_arena + c->data.glyph_run.text_offset, text) == 0) {
      return true;
    }
  }
  return false;
}

static size_t count_focus_rings(const MpxDrawList *list) {
  size_t rings = 0u;
  for (size_t i = 0u; i < list->cmd_count; ++i) {
    const MpxDrawCmd *c = &list->cmds[i];
    rings += c->type == MPX_DRAW_ROUND_RECT_9SLICE && c->color == 0u &&
             c->data.round_rect.border_color == MPX_FOCUS_OUTLINE_RGBA8;
  }
  return rings;
}

static const MpxDrawCmd *find_label(const MpxDrawList *list, const char *text) {
  for (size_t i = 0u; i < list->cmd_count; ++i) {
    const MpxDrawCmd *c = &list->cmds[i];
    if (c->type == MPX_DRAW_GLYPH_RUN &&
        strcmp(&list->text_arena[c->data.glyph_run.text_offset], text) == 0) {
      return c;
    }
  }
  return NULL;
}

/* Full-bleed picture and scrim, a clock that fits, a ringed skip button and a
 * header that stays put between Home and the Room. Takes a copy of the app. */
static void run_solo_hud_checks(MpxApp app) {
  static MpxDrawList list;
  const MpxTier tiers[] = {MPX_TIER_4, MPX_TIER_3, MPX_TIER_2};
  for (size_t i = 0; i < 3u; ++i) {
    const unsigned tier = (unsigned)tiers[i];
    app.tier = tiers[i];
    app.screen = MPX_SCREEN_PLAYER;
    app.player_pos_ms = 1420000u;
    app.player_dur_ms = 7680000u;
    app.player_paused = false;
    app.marker_count = 1u;
    app.markers[0] = (MpxMarker){MPX_MARKER_INTRO, 0u, 1500000u};
    EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "render solo HUD");
    const MpxRect vp = list.layout.viewport;
    const MpxRect safe = list.layout.safe_rect;
    EXPECT(list.cmds[0].type == MPX_DRAW_VIDEO_PLANE &&
               list.cmds[0].flags == MPX_DRAW_FLAG_FULL_BLEED &&
               list.cmds[0].rect.w == vp.w && list.cmds[0].rect.h == vp.h,
           "solo video covers viewport, tier %u", tier);
    int32_t scrim_bottom = 0;
    for (size_t c = 0u; c < list.cmd_count; ++c) {
      const MpxDrawCmd *cmd = &list.cmds[c];
      if (cmd->type == MPX_DRAW_GRADIENT_QUAD) {
        EXPECT(cmd->flags == MPX_DRAW_FLAG_FULL_BLEED && cmd->rect.w == vp.w,
               "HUD scrim spans viewport, tier %u", tier);
        scrim_bottom = cmd->rect.y + cmd->rect.h;
      }
    }
    EXPECT(scrim_bottom == vp.h, "HUD scrim reaches the bottom, tier %u", tier);
    const MpxDrawCmd *skip = find_label(&list, "Skip Intro");
    EXPECT(skip != NULL && skip->rect.x + skip->rect.w == safe.x + safe.w - 16 &&
               count_focus_rings(&list) == 1u,
           "Skip Intro is ringed, 16px from the safe edge, tier %u", tier);
    EXPECT(find_label(&list, "23:40 / 2:08:00") != NULL, "solo clock");
    app.player_paused = true;
    EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "render paused HUD");
    const MpxDrawCmd *clock = find_label(&list, "Paused · 23:40 / 2:08:00");
    EXPECT(clock != NULL &&
               mpx_measure_text_px(app.tier, "Paused · 23:40 / 2:08:00",
                                   clock->data.glyph_run.font_size_px) <=
                   clock->rect.w,
           "paused clock fits, tier %u", tier);

    app.screen = MPX_SCREEN_HOME;
    EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "render home header");
    const MpxDrawCmd *brand = find_label(&list, "⌘ Multiplex");
    MpxRect home = brand != NULL ? brand->rect : (MpxRect){0};
    app.screen = MPX_SCREEN_ROOM;
    EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "render room header");
    brand = find_label(&list, "⌘ Multiplex");
    EXPECT(brand != NULL && memcmp(&brand->rect, &home, sizeof(home)) == 0,
           "header does not move between Home and Room, tier %u", tier);
  }
}

static void run_past_the_end_test(void) {
  static MpxApp app;
  EXPECT(mpx_app_init(&app, NULL, 0u) == MPX_OK, "init end-of-title app");
  app.player_dur_ms = 120000u;
  MpxSyncEvent evt = {.kind = MPX_SYNC_EVT_REMOTE_STATE,
                      .now_ms = 10u,
                      .command_id = 1u,
                      .position_ms = 500000u,
                      .has_local_position = true,
                      .local_position_ms = 119000u};
  MpxSyncOutcome out = mpx_app_apply_remote_sync(&app, &evt);
  EXPECT(out.accepted && out.position_ms == 120000u &&
             app.player_pos_ms == 120000u,
         "a room clock past the end never seeks past the end");
}

static void run_app_controller_tests(void) {
  static MpxApp app;
  static MpxDrawList list;
  MpxAppConfig cfg = {"gamecube", "gc-dol001", MPX_TIER_4,
                      UINT64_C(24) * 1024u * 1024u};

  /* 1. Production init MUST start cleanly with empty state (no demo data) */
  EXPECT(mpx_app_init(&app, &cfg, 1000u) == MPX_OK, "app init");
  EXPECT(app.screen == MPX_SCREEN_PIN_AUTH && !app.authenticated,
         "prod init starts on PIN auth unauthenticated");
  EXPECT(app.shelves[0].item_count == 0u && app.seat_count == 0u,
         "prod init has empty catalog and seats");
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK,
         "prod empty PIN screen renders cleanly");
  EXPECT(mpx_app_set_screen(&app, MPX_SCREEN_HOME) == MPX_OK &&
             mpx_app_render(&app, &list, 16667u) == MPX_OK,
         "prod empty Home screen renders cleanly");

  /* 2. Explicit demo seeding for UI / host-sim flows */
  EXPECT(mpx_app_seed_demo(&app) == MPX_OK, "app seed demo");
  EXPECT(app.screen == MPX_SCREEN_HOME && app.shelves[0].item_count == 6u &&
             app.seat_count == 4u,
         "seed demo populates catalog and room");

  /* Verify Tier 4 Home proportional Inter measurement: ZERO clipped glyph runs! */
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "render seeded home t4");
  EXPECT(mpx_measure_text_px(MPX_TIER_4, "\xE2\x8C\x98", 18u) >= 16,
         "Multiplex Command logo glyph U+2318 baked into Tier 4 atlas");
  EXPECT(mpx_measure_text_px(MPX_TIER_2, "\xE2\x8C\x98", 28u) >= 24,
         "Multiplex Command logo glyph U+2318 baked into Tier 2 atlas");
  bool saw_solaris = false;
  bool saw_compact_meta = false;
  bool saw_brand_logo = false;
  for (size_t i = 0u; i < list.cmd_count; ++i) {
    const MpxDrawCmd *c = &list.cmds[i];
    if (c->type != (uint8_t)MPX_DRAW_GLYPH_RUN) {
      continue;
    }
    const char *txt = &list.text_arena[c->data.glyph_run.text_offset];
    int32_t px_w =
        mpx_measure_text_px(MPX_TIER_4, txt, c->data.glyph_run.font_size_px);
    EXPECT(px_w <= (int32_t)c->rect.w,
           "Tier 4 glyph run '%s' (%dpx) clips inside rect width %dpx", txt,
           px_w, (int)c->rect.w);
    if (strcmp(txt, "Solaris Drift") == 0) {
      saw_solaris = true;
    }
    if (strstr(txt, "\xE2\x8C\x98 Multiplex") != NULL) {
      saw_brand_logo = true;
    }
    if (strstr(txt, "2026") != NULL && strstr(txt, "2h 08m") != NULL) {
      saw_compact_meta = true;
    }
  }
  EXPECT(saw_solaris, "Tier 4 focused title Solaris Drift fits cleanly with Inter");
  EXPECT(saw_brand_logo, "Tier 4 Home emits Multiplex Command logo glyph");
  EXPECT(saw_compact_meta, "Tier 4 cinema metadata 2026 · 2h 08m fits unclipped");

  /* Hero primary action: Resume for in-progress items, Play for unwatched */
  {
    const MpxCatalogItem *hero = mpx_app_focused_item(&app);
    EXPECT(hero != NULL && hero->progress_pct > 0u,
           "seeded hero Solaris Drift has watch progress");
    bool saw_resume = false;
    bool saw_play = false;
    for (size_t i = 0u; i < list.cmd_count; ++i) {
      const MpxDrawCmd *c = &list.cmds[i];
      if (c->type != (uint8_t)MPX_DRAW_GLYPH_RUN) {
        continue;
      }
      const char *txt = &list.text_arena[c->data.glyph_run.text_offset];
      saw_resume = saw_resume || strcmp(txt, "\xE2\x96\xB6  Resume") == 0;
      saw_play = saw_play || strcmp(txt, "\xE2\x96\xB6  Play") == 0;
    }
    EXPECT(saw_resume && !saw_play,
           "in-progress hero primary button reads Resume, not Play");
  }

  /* Explicitly verify proportional ellipsizer truncates an overlong string cleanly */
  static MpxDrawList ellip_list;
  EXPECT(mpx_drawlist_reset(&ellip_list, MPX_TIER_4) == MPX_OK, "ellip reset");
  MpxRect narrow_r = {40, 40, 72, 20};
  EXPECT(mpx_draw_glyph_run_ellipsized(&ellip_list, narrow_r,
                                       "A Very Long Cinema Title That Overflows",
                                       MPX_COLOR_TEXT_PRIMARY_RGBA8, 14u,
                                       MPX_ALIGN_LEFT, 0u) == MPX_OK,
         "ellip emit");
  EXPECT(ellip_list.cmd_count == 1u, "ellip emitted 1 cmd");
  if (ellip_list.cmd_count == 1u) {
    const char *et = &ellip_list.text_arena[ellip_list.cmds[0].data.glyph_run.text_offset];
    int32_t ew = mpx_measure_text_px(MPX_TIER_4, et, 14u);
    EXPECT(ew <= narrow_r.w && strstr(et, "\xE2\x80\xA6") != NULL,
           "proportional ellipsizer truncated cleanly to '%s' (%dpx <= %dpx)",
           et, ew, (int)narrow_r.w);
  }

  /* PIN Auth -> Home transition */
  EXPECT(mpx_app_set_screen(&app, MPX_SCREEN_PIN_AUTH) == MPX_OK, "pin screen");
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "render pin");
  EXPECT(has_room_label(&list, "Waiting for approval") &&
             count_focus_rings(&list) == 1u,
         "PIN shows its waiting state and rings only the focused button");
  MpxInputState inp = {0, MPX_BTN_ACCEPT, 0, 0};
  EXPECT(mpx_app_tick(&app, &inp, 1100u) == MPX_OK &&
             app.screen == MPX_SCREEN_HOME,
         "pin accept -> home");

  /* Explicit D-pad focus graph + per-shelf focus memory */
  app.home_zone = MPX_HOME_FOCUS_SHELF;
  app.active_shelf = 0u;
  app.shelf_focus_col[0] = 0u;
  inp.buttons_pressed = MPX_BTN_RIGHT;
  (void)mpx_app_tick(&app, &inp, 1200u);
  (void)mpx_app_tick(&app, &inp, 1300u);
  EXPECT(app.shelf_focus_col[0] == 2u, "movies col 2");

  /* Down to TV Shows (seeded col 1), move right to col 3 */
  inp.buttons_pressed = MPX_BTN_DOWN;
  (void)mpx_app_tick(&app, &inp, 1400u);
  EXPECT(app.active_shelf == 1u && app.shelf_focus_col[1] == 1u,
         "tv shows shelf restored col 1");
  inp.buttons_pressed = MPX_BTN_RIGHT;
  (void)mpx_app_tick(&app, &inp, 1500u);
  (void)mpx_app_tick(&app, &inp, 1600u);
  EXPECT(app.shelf_focus_col[1] == 3u, "tv shows col 3");

  /* Up back to Movies -> MUST remember col 2! */
  inp.buttons_pressed = MPX_BTN_UP;
  (void)mpx_app_tick(&app, &inp, 1700u);
  EXPECT(app.active_shelf == 0u && app.shelf_focus_col[0] == 2u,
         "per-shelf focus memory restored movies col 2");
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "render home t4");

  /* Accept -> Detail Sheet -> Play -> Live TV / Music / Photo modes */
  inp.buttons_pressed = MPX_BTN_ACCEPT;
  (void)mpx_app_tick(&app, &inp, 1800u);
  EXPECT(app.screen == MPX_SCREEN_DETAIL, "detail sheet opened");
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "render detail");

  inp.buttons_pressed = MPX_BTN_ACCEPT;
  (void)mpx_app_tick(&app, &inp, 1900u);
  EXPECT(app.screen == MPX_SCREEN_PLAYER &&
             app.player_kind == MPX_MEDIA_MOVIE && !app.player_in_room,
         "player vod started");
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "render player vod");
  run_solo_hud_checks(app);

  /* Switch to Live TV channel & test channel switcher */
  app.player_kind = MPX_MEDIA_LIVE_TV;
  app.player_shelf = 2u;
  app.player_col = 0u;
  inp.buttons_pressed = MPX_BTN_R1;
  (void)mpx_app_tick(&app, &inp, 2000u);
  EXPECT(app.player_col == 1u, "live tv channel switched");
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "render live tv");

  /* Watch Together Room: only real playback controls (Pause / Play and Leave),
   * no manual Ready toggle button. */
  inp.buttons_pressed = MPX_BTN_MENU;
  (void)mpx_app_tick(&app, &inp, 2100u);
  EXPECT(app.screen == MPX_SCREEN_ROOM &&
             app.prev_screen == MPX_SCREEN_PLAYER && app.player_in_room,
         "menu brings solo playback into the room");
  EXPECT(app.room_zone == MPX_ROOM_FOCUS_SYNC_PLAY,
         "room focus defaults to Pause/Play control");
  inp.buttons_pressed = MPX_BTN_LEFT;
  (void)mpx_app_tick(&app, &inp, 2150u);
  EXPECT(app.room_zone == MPX_ROOM_FOCUS_SYNC_PLAY,
         "left stays on Pause/Play (no manual Ready button)");
  bool was_ready = app.seats[app.local_seat_index].ready;
  bool was_paused = app.sync.paused;
  inp.buttons_pressed = MPX_BTN_ACCEPT;
  (void)mpx_app_tick(&app, &inp, 2200u);
  EXPECT(app.sync.paused == !was_paused, "accept toggles SyncPlay pause/play");
  EXPECT(app.seats[app.local_seat_index].ready == was_ready,
         "room button never manually mutates seat.ready");

  /* The Room has one row of 2 controls: Pause / Play, Leave */
  inp.buttons_pressed = MPX_BTN_RIGHT;
  (void)mpx_app_tick(&app, &inp, 2300u);
  EXPECT(app.room_zone == MPX_ROOM_FOCUS_LEAVE, "right moves to Leave");
  (void)mpx_app_tick(&app, &inp, 2310u);
  EXPECT(app.room_zone == MPX_ROOM_FOCUS_LEAVE, "right stops at Leave");
  inp.buttons_pressed = MPX_BTN_DOWN;
  (void)mpx_app_tick(&app, &inp, 2330u);
  EXPECT(app.room_zone == MPX_ROOM_FOCUS_LEAVE, "down keeps room focus");
  inp.buttons_pressed = MPX_BTN_LEFT;
  (void)mpx_app_tick(&app, &inp, 2340u);
  EXPECT(app.room_zone == MPX_ROOM_FOCUS_SYNC_PLAY, "left moves to Pause/Play");

  /* The offline seat must neither appear nor hold up the room. */
  app.player_shelf = 0u;
  app.player_col = 0u;
  app.player_kind = MPX_MEDIA_MOVIE;
  app.player_dur_ms = app.shelves[0].items[0].duration_ms;
  app.player_pos_ms = 1420000u;
  app.sync_ok = true;
  const MpxTier room_tiers[] = {MPX_TIER_4, MPX_TIER_3, MPX_TIER_2};
  for (size_t rti = 0; rti < 3u; ++rti) {
    app.tier = room_tiers[rti];
    app.sync.paused = false;
    app.seats[2].ready = true;
    EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "render synced room");
    const MpxDrawCmd *video = &list.cmds[0];
    EXPECT(video->type == MPX_DRAW_VIDEO_PLANE &&
               video->flags == MPX_DRAW_FLAG_FULL_BLEED && video->rect.x == 0 &&
               video->rect.y == 0 && video->rect.w == list.layout.viewport.w &&
               video->rect.h == list.layout.viewport.h &&
               video->data.video_plane.radius_px == 0u,
           "room video covers viewport, tier %u", (unsigned)app.tier);
    EXPECT(has_room_label(&list, "Solaris Drift") &&
               has_room_label(&list, "3 watching · In sync") &&
               has_room_label(&list, "Playing · Everyone is ready") &&
               has_room_label(&list, "23:40") &&
               has_room_label(&list, "2:08:00") &&
               has_room_label(&list, "Pause") && has_room_label(&list, "Leave Room"),
           "synced room title, presence, transport and clocks");
    app.sync.paused = true;
    app.seats[2].ready = false;
    EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK &&
               has_room_label(&list, "Buffering: Maya") &&
               has_room_label(&list, "Paused · Waiting for 1 viewer") &&
               has_room_label(&list, "▶ Play") &&
               !has_room_label(&list, "Offline") && !has_room_label(&list, "K"),
           "room reports only the present buffering viewer");
    for (size_t ci = 0u; ci < list.cmd_count; ++ci) {
      const MpxDrawCmd *c = &list.cmds[ci];
      if (c->type != MPX_DRAW_GLYPH_RUN) {
        continue;
      }
      const char *txt = &list.text_arena[c->data.glyph_run.text_offset];
      int32_t width =
          mpx_measure_text_px(app.tier, txt, c->data.glyph_run.font_size_px);
      EXPECT(width <= c->rect.w, "room text '%s' fits", txt);
      if (strcmp(txt, "▶ Play") == 0 || strcmp(txt, "Leave Room") == 0) {
        EXPECT(c->rect.w <= width + 2 * c->rect.h, "compact control '%s'", txt);
      }
    }
  }
  app.tier = MPX_TIER_4;

  app.room_zone = MPX_ROOM_FOCUS_LEAVE;
  inp.buttons_pressed = MPX_BTN_ACCEPT;
  (void)mpx_app_tick(&app, &inp, 2400u);
  EXPECT(app.screen == MPX_SCREEN_HOME && !app.player_in_room &&
             app.room_zone == MPX_ROOM_FOCUS_SYNC_PLAY,
         "leave exits the room to Home and resets focus");
  (void)mpx_app_set_screen(&app, MPX_SCREEN_PLAYER);
  inp.buttons_pressed = MPX_BTN_MENU;
  (void)mpx_app_tick(&app, &inp, 2450u);
  EXPECT(app.screen == MPX_SCREEN_ROOM && app.player_in_room,
         "menu re-enters the room after leaving");

  char perf_buf[512];
  size_t perf_len = 0u;
  EXPECT(mpx_app_format_perf_json(&app, perf_buf, sizeof(perf_buf),
                                  &perf_len) == MPX_OK,
         "app perf json");
  EXPECT(strstr(perf_buf, "MPX_PERF {") != NULL &&
             strstr(perf_buf, "\"platform\":\"gamecube\"") != NULL,
         "app perf payload");

  app.last_drift_ms = -82;
  inp.buttons_pressed = MPX_BTN_BACK;
  (void)mpx_app_tick(&app, &inp, 2500u);
  EXPECT(app.screen == MPX_SCREEN_HOME && !app.player_in_room &&
             app.last_drift_ms == 0,
         "back clears room playback and drift");
  (void)mpx_app_set_screen(&app, MPX_SCREEN_PLAYER);
  inp.buttons_pressed = MPX_BTN_MENU;
  (void)mpx_app_tick(&app, &inp, 2600u);
  app.last_drift_ms = 42;
  EXPECT(mpx_app_set_screen(&app, MPX_SCREEN_DETAIL) == MPX_OK &&
             !app.player_in_room && app.last_drift_ms == 0,
         "programmatic room exit clears playback and drift");

  printf("  [PASS] MpxApp (5 screens, focus memory, 5 media kinds, SyncPlay "
         "Room + MPX_PERF)\n");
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

static void assert_drawlist_no_banned_live_copy(const MpxDrawList *list,
                                                const char *ctx_label,
                                                bool check_zero_avatars) {
  static const char *const k_banned[] = {
      "MPX-4821",
      "Join on plex.tv",
      "Send a message",
      "Popcorn",
      "Room Invite",
      "You can still start the room and share its link.",
      "Start the room and share its link instead.",
      "No Plex friends found",
      "share the link",
      "Join a Watch Together room by ID",
      "https://multiplex.gg/r/",
      "Solaris Drift",
      "LIVE-SYNC",
      "web-guest-04",
      "Audio: Original 5.1 Surround",
      "Subtitles: English (SDH)",
      "Offline Demo",
      "Live CH 0.0",
      "Set Ready",
      "Not Ready"};
  for (size_t ci = 0u; ci < list->cmd_count; ++ci) {
    const MpxDrawCmd *c = &list->cmds[ci];
    if (c->type == (uint8_t)MPX_DRAW_TEXTURE_QUAD) {
      EXPECT(c->data.texture_quad.texture_id != 1101u &&
                 c->data.texture_quad.texture_id != 101u,
             "%s leaked demo texture_id %u", ctx_label,
             (unsigned)c->data.texture_quad.texture_id);
      continue;
    }
    if (c->type != (uint8_t)MPX_DRAW_GLYPH_RUN) {
      continue;
    }
    const char *txt = &list->text_arena[c->data.glyph_run.text_offset];
    for (size_t bi = 0u; bi < sizeof(k_banned) / sizeof(k_banned[0]); ++bi) {
      EXPECT(strstr(txt, k_banned[bi]) == NULL,
             "%s emitted banned live UI string '%s' in '%s'", ctx_label,
             k_banned[bi], txt);
    }
    if (check_zero_avatars) {
      EXPECT(strcmp(txt, "A") != 0 && strcmp(txt, "M") != 0 &&
                 strcmp(txt, "K") != 0,
             "%s emitted fake avatar badge '%s' when seat_count == 0",
             ctx_label, txt);
    }
  }
}

static void run_live_mode_parity_sweep_tests(void) {
  /* 1. Formatting helpers verified against spec/conformance/parity.contract.json */
  char buf[64];
  mpx_format_episode_code(1u, 1u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "S1 \xC2\xB7 E1") == 0, "ep 1x1: got '%s'", buf);
  mpx_format_episode_code(1u, 9u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "S1 \xC2\xB7 E9") == 0, "ep 1x9: got '%s'", buf);
  mpx_format_episode_code(10u, 12u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "S10 \xC2\xB7 E12") == 0, "ep 10x12: got '%s'", buf);

  mpx_format_duration(60000u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "1m") == 0, "dur 60000: got '%s'", buf);
  mpx_format_duration(2700000u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "45m") == 0, "dur 2700000: got '%s'", buf);
  mpx_format_duration(3600000u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "1h") == 0, "dur 3600000: got '%s'", buf);
  mpx_format_duration(7260000u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "2h 1m") == 0, "dur 7260000: got '%s'", buf);
  mpx_format_duration(8640000u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "2h 24m") == 0, "dur 8640000: got '%s'", buf);

  mpx_format_remaining_time(1320000u, 1290000u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "1m left") == 0, "rem 1m: got '%s'", buf);
  mpx_format_remaining_time(2700000u, 0u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "45m left") == 0, "rem 45m: got '%s'", buf);
  mpx_format_remaining_time(7200000u, 0u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "2h left") == 0, "rem 2h: got '%s'", buf);
  mpx_format_remaining_time(7320000u, 60000u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "2h 1m left") == 0, "rem 2h 1m: got '%s'", buf);

  mpx_format_item_count(0u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "0 items") == 0, "count 0: got '%s'", buf);
  mpx_format_item_count(1u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "1 item") == 0, "count 1: got '%s'", buf);
  mpx_format_item_count(42u, buf, sizeof(buf));
  EXPECT(strcmp(buf, "42 items") == 0, "count 42: got '%s'", buf);

  /* 2. Exhaustive LIVE-mode state-tree & draw-list sweep:
   * 5 screens x 5 media kinds x 3 tiers (75 full renders) + empty-room check. */
  static MpxApp live_app;
  static MpxDrawList list;
  const MpxScreen screens[5] = {MPX_SCREEN_PIN_AUTH, MPX_SCREEN_HOME,
                                MPX_SCREEN_DETAIL, MPX_SCREEN_PLAYER,
                                MPX_SCREEN_ROOM};
  const MpxMediaKind kinds[5] = {MPX_MEDIA_MOVIE, MPX_MEDIA_TV,
                                 MPX_MEDIA_LIVE_TV, MPX_MEDIA_MUSIC,
                                 MPX_MEDIA_PHOTO};
  const MpxTier tiers[3] = {MPX_TIER_2, MPX_TIER_3, MPX_TIER_4};

  size_t states_checked = 0u;
  for (size_t ti = 0u; ti < 3u; ++ti) {
    MpxAppConfig cfg = {"console-live", "dev-live-01", tiers[ti],
                        UINT64_C(256) * 1024u * 1024u};
    EXPECT(mpx_app_init(&live_app, &cfg, 1000u) == MPX_OK, "live app init");
    EXPECT(!live_app.is_demo_mode, "mpx_app_init must clear is_demo_mode");
    live_app.authenticated = true;
    snprintf(live_app.pin_code, sizeof(live_app.pin_code), "Z9Q2");

    /* Populate realistic live catalog items across all 5 media kinds */
    for (size_t ki = 0u; ki < 5u; ++ki) {
      MpxCatalogShelf *sh = &live_app.shelves[ki];
      sh->item_count = 1u;
      MpxCatalogItem *it = &sh->items[0];
      memset(it, 0, sizeof(*it));
      it->kind = kinds[ki];
      it->texture_id = 0u;
      it->backdrop_texture_id = 0u;
      snprintf(it->rating_key, sizeof(it->rating_key), "%zu", 500u + ki);
      if (kinds[ki] == MPX_MEDIA_MOVIE) {
        it->duration_ms = 7260000u;
        it->progress_pct = 25u;
        snprintf(it->title, sizeof(it->title), "12 Angry Men");
        snprintf(it->subtitle, sizeof(it->subtitle), "1957 \xC2\xB7 2h 1m");
        snprintf(it->metadata, sizeof(it->metadata), "1957 \xC2\xB7 2h 1m");
      } else if (kinds[ki] == MPX_MEDIA_TV) {
        it->duration_ms = 2700000u;
        it->progress_pct = 10u;
        snprintf(it->title, sizeof(it->title), "Freedom Day");
        snprintf(it->subtitle, sizeof(it->subtitle), "S1 \xC2\xB7 E1 \xC2\xB7 45m");
        snprintf(it->metadata, sizeof(it->metadata), "Silo \xC2\xB7 S1 \xC2\xB7 E1");
      } else if (kinds[ki] == MPX_MEDIA_LIVE_TV) {
        it->duration_ms = 3600000u;
        it->channel_number = 0u; /* Must render "Live TV", never "Live CH 0.0" */
        snprintf(it->title, sizeof(it->title), "Local Broadcast");
        snprintf(it->subtitle, sizeof(it->subtitle), "Live TV");
        snprintf(it->metadata, sizeof(it->metadata), "Live TV");
      } else if (kinds[ki] == MPX_MEDIA_MUSIC) {
        it->duration_ms = 240000u;
        snprintf(it->title, sizeof(it->title), "Nocturne Op 9");
        snprintf(it->subtitle, sizeof(it->subtitle), "Chopin \xC2\xB7 4m");
        snprintf(it->metadata, sizeof(it->metadata), "Chopin \xC2\xB7 4m");
      } else {
        it->duration_ms = 6000u;
        snprintf(it->title, sizeof(it->title), "Harbor Sunrise");
        snprintf(it->subtitle, sizeof(it->subtitle), "2026");
        snprintf(it->metadata, sizeof(it->metadata), "2026");
      }
    }

    for (size_t ki = 0u; ki < 5u; ++ki) {
      live_app.active_shelf = (uint8_t)ki;
      live_app.detail_shelf = (uint8_t)ki;
      live_app.detail_col = 0u;
      live_app.player_shelf = (uint8_t)ki;
      live_app.player_col = 0u;
      live_app.player_kind = kinds[ki];
      live_app.player_dur_ms = live_app.shelves[ki].items[0].duration_ms;
      live_app.seat_count = 0u;

      for (size_t si = 0u; si < 5u; ++si) {
        live_app.screen = screens[si];
        EXPECT(mpx_app_render(&live_app, &list, 16667u) == MPX_OK,
               "live render tier=%u kind=%zu screen=%zu", (unsigned)tiers[ti],
               ki, si);
        EXPECT(mpx_drawlist_validate_safe_area(&list) == MPX_OK,
               "live safe area tier=%u kind=%zu screen=%zu",
               (unsigned)tiers[ti], ki, si);
        char label[64];
        snprintf(label, sizeof(label), "live(t=%u,k=%zu,s=%zu)",
                 (unsigned)tiers[ti], ki, si);
        assert_drawlist_no_banned_live_copy(&list, label, true);
        for (size_t ci = 0; ci < list.cmd_count; ++ci) {
          const MpxDrawCmd *cmd = &list.cmds[ci];
          if (cmd->type == MPX_DRAW_GLYPH_RUN) {
            uint8_t px = cmd->data.glyph_run.font_size_px;
            uint8_t crt = tiers[ti] == MPX_TIER_4;
            uint16_t scale = 0;
            const MpxFontFace *face = mpx_font_atlas_select(px, crt, &scale);
            EXPECT(face->deflicker_480i == crt && face->px_size == px &&
                       scale == 256u,
                   "%s needs native %upx text", label, px);
          }
        }
        states_checked++;
      }
    }

    /* Empty room with np_item == NULL must render "No Media Selected" and no demo textures */
    EXPECT(mpx_app_init(&live_app, &cfg, 1000u) == MPX_OK, "empty live init");
    live_app.authenticated = true;
    live_app.screen = MPX_SCREEN_ROOM;
    EXPECT(mpx_app_render(&live_app, &list, 16667u) == MPX_OK,
           "empty live room render");
    assert_drawlist_no_banned_live_copy(&list, "empty-live-room", true);
    bool saw_no_media = false;
    for (size_t ci = 0u; ci < list.cmd_count; ++ci) {
      const MpxDrawCmd *c = &list.cmds[ci];
      if (c->type == (uint8_t)MPX_DRAW_GLYPH_RUN &&
          strcmp(&list.text_arena[c->data.glyph_run.text_offset],
                 "No Media Selected") == 0) {
        saw_no_media = true;
      }
    }
    EXPECT(saw_no_media, "empty live room must render 'No Media Selected'");
  }
  EXPECT(states_checked == 75u, "expected 75 state-tree combinations, got %zu",
         states_checked);

  /* Demo mode explicitly renders the "Offline Demo" indicator on Home */
  MpxAppConfig dcfg = {"gamecube", "gc-demo", MPX_TIER_4,
                       UINT64_C(24) * 1024u * 1024u};
  EXPECT(mpx_app_init(&live_app, &dcfg, 1000u) == MPX_OK, "demo init");
  EXPECT(mpx_app_seed_demo(&live_app) == MPX_OK && live_app.is_demo_mode,
         "demo seed sets is_demo_mode");
  EXPECT(mpx_app_render(&live_app, &list, 16667u) == MPX_OK, "demo home render");
  bool saw_offline_demo = false;
  for (size_t ci = 0u; ci < list.cmd_count; ++ci) {
    const MpxDrawCmd *c = &list.cmds[ci];
    if (c->type == (uint8_t)MPX_DRAW_GLYPH_RUN &&
        strcmp(&list.text_arena[c->data.glyph_run.text_offset],
               "Offline Demo") == 0) {
      saw_offline_demo = true;
    }
  }
  EXPECT(saw_offline_demo, "demo mode Home must render 'Offline Demo'");

  /* 3. Live SyncPlay wire compliance test for syncplay.plex.tv */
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

  printf("  [PASS] live-mode parity sweep (%zu states + formatting vectors + "
         "live SyncPlay wire)\n",
         states_checked);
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
      *resp = (MpxHttpResponse){403, 0};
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
              "{\"key\":\"3\",\"title\":\"Empty\",\"type\":\"movie\"},"
              "{\"key\":\"1\",\"title\":\"Movies\",\"type\":\"movie\"},"
              "{\"key\":\"2\",\"title\":\"TV Shows\",\"type\":\"show\"},"
              "{\"key\":\"5\",\"title\":\"Docs\",\"type\":\"movie\"},"
              "{\"key\":\"6\",\"title\":\"More\",\"type\":\"show\"},"
              "{\"key\":\"4\",\"title\":\"Anime\",\"type\":\"show\"}]}}";
  } else {
    *resp = (MpxHttpResponse){404, 0};
    return MPX_OK;
  }
  size_t n = strlen(payload);
  if (n > cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  memcpy(out, payload, n);
  *resp = (MpxHttpResponse){200, n};
  return MPX_OK;
}

/* Default libraries, by demo and by Plex name, plus Continue Watching: at 480i
 * no tab may be shortened. The wordmark gives way to the logo instead. */
static void run_tier4_nav_tests(void) {
  static MpxApp app;
  static MpxDrawList list;
  MpxAppConfig cfg = {"gamecube", "gc-01", MPX_TIER_4,
                      UINT64_C(24) * 1024u * 1024u};
  for (unsigned plex_names = 0; plex_names < 2u; ++plex_names) {
    for (unsigned tabs = 5; tabs <= 6u; ++tabs) {
      EXPECT(mpx_app_init(&app, &cfg, 1000u) == MPX_OK &&
                 mpx_app_seed_demo(&app) == MPX_OK,
             "seed nav test");
      if (plex_names)
        strcpy(app.shelves[1].heading, "TV Shows");
      if (tabs == 6u) {
        app.shelves[MPX_APP_CONTINUE_SHELF] = app.shelves[0];
        strcpy(app.shelves[MPX_APP_CONTINUE_SHELF].heading,
               "Continue Watching");
        app.active_shelf = MPX_APP_CONTINUE_SHELF;
      }
      EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "render nav");
      unsigned seen = 0;
      for (size_t i = 0; i < list.cmd_count; ++i) {
        const MpxDrawCmd *cmd = &list.cmds[i];
        if (cmd->type != MPX_DRAW_GLYPH_RUN || cmd->layer != 6u ||
            cmd->rect.y != list.layout.safe_rect.y + 6)
          continue;
        const char *label = list.text_arena + cmd->data.glyph_run.text_offset;
        EXPECT(strstr(label, "…") == NULL, "%u-tab nav shortened '%s'", tabs,
               label);
        ++seen;
      }
      EXPECT(seen == tabs, "expected %u nav tabs, got %u", tabs, seen);
      EXPECT(tabs == 5u || (has_room_label(&list, "Continue") &&
                            has_room_label(&list, "Continue Watching") &&
                            has_room_label(&list, "⌘")),
             "six tabs use the short tab, full heading and compact logo");
    }
  }
  printf("  [PASS] Tier 4 nav fits five and six default tabs\n");
}

static void check_tabs(MpxApp *app, const char *const *names, size_t count) {
  static MpxDrawList list;
  EXPECT(mpx_app_render(app, &list, 16667) == MPX_OK, "render library tabs");
  int right = 0;
  size_t tabs = 0;
  for (size_t i = 0; i < list.cmd_count; ++i) {
    const MpxDrawCmd *cmd = &list.cmds[i];
    if (cmd->type != MPX_DRAW_GLYPH_RUN)
      continue;
    const char *label = list.text_arena + cmd->data.glyph_run.text_offset;
    if (strstr(label, "Multiplex"))
      right = cmd->rect.x + cmd->rect.w;
    if (cmd->layer == 6 && cmd->rect.y == list.layout.safe_rect.y + 6) {
      EXPECT(cmd->rect.x >= right &&
                 mpx_measure_text_px(app->tier, label,
                                     cmd->data.glyph_run.font_size_px) <=
                     cmd->rect.w,
             "tab '%s' fits without overlap", label);
      EXPECT(tabs < count && (names ? !strcmp(label, names[tabs])
                                    : strstr(label, "…") != NULL),
             "unexpected library tab %s", label);
      right = cmd->rect.x + cmd->rect.w;
      ++tabs;
    }
    if (!strcmp(label, "Room"))
      EXPECT(cmd->rect.x > right, "library tabs stay clear of Room");
  }
  EXPECT(tabs == count, "expected %zu tabs, got %zu", count, tabs);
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
  EXPECT(mpx_plex_fetch_catalog(&client, &app) == MPX_OK && http.pages == 5 &&
             app.active_shelf == 0 && app.shelves[0].kind == MPX_MEDIA_TV &&
             app.shelves[2].kind == MPX_MEDIA_TV &&
             !strcmp(app.shelves[3].section_key, "3") &&
             !app.shelves[3].pinned &&
             !strcmp(app.shelves[4].heading, "Docs") && !app.shelves[4].pinned,
         "pins precede server order, including sections beyond the first five");
  const char *tabs[] = {"Anime", "Movies", "TV Shows", "Docs"};
  check_tabs(&app, tabs, 3);
  for (size_t i = 0; i < 3; ++i) {
    EXPECT(app.shelves[i].pinned &&
               !strcmp(app.shelves[i].section_key, pins[i].directory_id),
           "shelf matches pin %zu", i);
    app.shelves[i].pinned = false;
  }
  check_tabs(&app, tabs, 4);
  app.shelves[2].item_count = 0;
  const uint32_t steps[] = {MPX_BTN_L1, MPX_BTN_R1, MPX_BTN_DOWN, MPX_BTN_DOWN,
                            MPX_BTN_UP, MPX_BTN_R1, MPX_BTN_L1};
  const uint8_t targets[] = {4, 0, 1, 4, 1, 4, 1};
  for (size_t i = 0; i < sizeof(targets); ++i) {
    MpxInputState input = {.buttons_pressed = steps[i]};
    EXPECT(mpx_app_tick(&app, &input, i + 1) == MPX_OK &&
               app.active_shelf == targets[i],
           "skip empty shelves at step %zu", i);
  }
  for (size_t i = 0; i < MPX_APP_SHELF_COUNT; ++i) {
    app.shelves[i].item_count = 1;
    strcpy(app.shelves[i].heading, "A very long library collection");
  }
  app.seat_count = 3;
  check_tabs(&app, NULL, MPX_APP_SHELF_COUNT);
  http.user = NULL;
  EXPECT(mpx_plex_fetch_catalog(&client, &app) == MPX_OK &&
             app.active_shelf == 1 && !app.shelves[1].pinned &&
             !strcmp(app.shelves[1].heading, "Movies"),
         "settings timeout falls back to first populated PMS section");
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
  http.user = "{\"settings\":[]}";
  EXPECT(mpx_plex_fetch_pinned_sources(&client, pins, 3, &count) == MPX_OK &&
             count == 0,
         "no experience is an empty sidebar");
  app.screen = MPX_SCREEN_DETAIL;
  app.detail_shelf = 1;
  app.detail_option_idx = 2;
  MpxInputState accept = {.buttons_pressed = MPX_BTN_ACCEPT};
  EXPECT(mpx_app_tick(&app, &accept, 12) == MPX_OK &&
             app.library_pin_requested &&
             mpx_plex_toggle_detail_pin(&client, &app) == MPX_ERR_PROTOCOL &&
             http.posts == 1 && !app.shelves[1].pinned &&
             !app.library_pin_requested && app.screen == MPX_SCREEN_DETAIL,
         "failed pin write leaves existing shelf and detail menu intact");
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
      "  [PASS] Plex sidebar order, fallback, navigation and bounded tabs\n");
}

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
              "<Video ratingKey='42' title='Test' thumb='/thumb/42' "
              "art='/art/42?a=1&amp;b=2'><Media><Part/></Media></Video>"
              "<Directory ratingKey='43' title='Second'/></MediaContainer>"
            : "{\"MediaContainer\":{\"totalSize\":2,\"Metadata\":["
              "{\"ratingKey\":\"42\",\"title\":\"Test\",\"thumb\":\"/thumb/"
              "42\","
              "\"art\":\"/art/"
              "42?a=1&b=2\"},{\"ratingKey\":\"43\",\"title\":\"Second\"}]}}";
  } else if (strstr(url, "/library/sections")) {
    payload = xml ? "<MediaContainer><Directory type='movie' "
                    "key='1'/></MediaContainer>"
                  : "{\"MediaContainer\":{\"Directory\":[{\"type\":\"movie\","
                    "\"key\":\"1\"}]}}";
  } else if (strstr(url, "/photo/:/transcode?")) {
    EXPECT(strstr(headers, "Accept: image/jpeg\r\n") &&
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
    *resp = (MpxHttpResponse){200, sizeof(jpeg_420)};
    return MPX_OK;
  } else {
    *resp = (MpxHttpResponse){404, 0};
    return MPX_OK;
  }
  size_t len = strlen(payload);
  if (len > cap)
    return MPX_ERR_BUFFER_TOO_SMALL;
  memcpy(out, payload, len);
  *resp = (MpxHttpResponse){200, len};
  return MPX_OK;
}

static void run_artwork_tests(void) {
  static MpxApp app;
  MpxAppConfig cfg = {"test", "images", MPX_TIER_2, 1024 * 1024};
  for (int i = 0; i < 2; ++i) {
    bool xml = i != 0;
    MpxPlexClient client;
    MpxNetHal net = {.ctx = &xml, .http_request = artwork_http};
    uint8_t io[512], jpg[sizeof(jpeg_420)];
    EXPECT(mpx_app_init(&app, &cfg, 0) == MPX_OK &&
               mpx_plex_init(&client, net, (MpxStorageHal){0},
                             "https://pms.test:32400", "images", io,
                             sizeof(io)) == MPX_OK,
           "artwork setup");
    strcpy(client.token, "test-token");
    EXPECT(mpx_plex_fetch_catalog(&client, &app) == MPX_OK, "%s catalog",
           xml ? "XML" : "JSON");
    MpxCatalogItem *items = app.shelves[0].items;
    EXPECT(!app.shelves[1].item_count && !app.shelves[1].heading[0] &&
               !app.shelves[1].section_key[0] && !app.shelves[1].pinned,
           "unused shelf has no title, key or pin");
    EXPECT(app.shelves[0].item_count == 2 &&
               !strcmp(items[0].thumb, "/thumb/42") &&
               !strcmp(items[0].art, "/art/42?a=1&b=2") && !items[1].thumb[0] &&
               !items[1].art[0],
           "optional thumb and art");
    const char *path = xml ? "https://img.test/a b" : items[0].art;
    size_t len;
    EXPECT(mpx_plex_fetch_artwork(&client, path, 320, 180, jpg, sizeof(jpg),
                                  &len) == MPX_OK &&
               len == sizeof(jpg) && !memcmp(jpg, jpeg_420, len),
           "fetch binary JPEG into caller buffer");
    EXPECT(mpx_plex_fetch_artwork(&client, path, 320, 180, jpg, 1, &len) ==
                   MPX_ERR_BUFFER_TOO_SMALL &&
               len == 0,
           "propagate small buffer");
  }
  printf("  [PASS] Plex JSON/XML catalog and artwork requests\n");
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

static void run_fb_render_tests(void) {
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
                      UINT64_C(32) * 1024u * 1024u};
  EXPECT(mpx_app_init(&app, &cfg, 1000u) == MPX_OK, "fb app init");
  EXPECT(mpx_app_seed_demo(&app) == MPX_OK, "fb app seed demo");
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "fb render home list");

  MpxFbTarget target = {fb, 640u, 480u, 640u, MPX_FB_PIX_ARGB8888, true};
  EXPECT(mpx_fb_render_drawlist(&renderer, &target, &list) == MPX_OK,
         "fb render Home drawlist");
  EXPECT(renderer.glyphs_rendered > 20u && renderer.cmds_rendered > 10u,
         "fb renderer drew real Inter glyphs and drawlist primitives");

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

  /* Video plane with live YUV420p decoder hook on Room screen */
  MpxFbVideoHook vhook = {&vpat, test_pull_video};
  mpx_fb_renderer_set_video_hook(&renderer, vhook);
  EXPECT(mpx_app_set_screen(&app, MPX_SCREEN_ROOM) == MPX_OK, "fb room screen");
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK, "fb room drawlist");
  target.format = MPX_FB_PIX_PS2_ABGR8888;
  EXPECT(mpx_fb_render_drawlist(&renderer, &target, &list) == MPX_OK,
         "fb render Room drawlist with PS2 CT32 format");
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

/* The sheet must hug its rows: every option drawn, whole, inside the safe area,
 * with the same inset below the last row as beside it. */
static void expect_detail_sheet_hugs_rows(const MpxDrawList *list,
                                          size_t options) {
  const MpxDrawCmd *panel = NULL;
  size_t rows = 0u;
  int32_t inset = 0, last_bottom = 0;
  for (size_t i = 0u; i < list->cmd_count; ++i) {
    const MpxDrawCmd *cmd = &list->cmds[i];
    if (cmd->type != MPX_DRAW_ROUND_RECT_9SLICE)
      continue;
    if (cmd->layer == 24u) {
      panel = cmd;
    } else if (cmd->layer == 25u && panel != NULL) {
      ++rows;
      inset = cmd->rect.x - panel->rect.x;
      EXPECT(rows == 1u || cmd->rect.y > last_bottom, "detail rows overlap");
      last_bottom = cmd->rect.y + cmd->rect.h;
    }
  }
  EXPECT(panel != NULL && rows == options, "tier %u drew %zu of %zu rows",
         (unsigned)list->layout.tier, rows, options);
  if (panel == NULL)
    return;
  const MpxRect safe = list->layout.safe_rect;
  EXPECT(panel->rect.y >= safe.y &&
             panel->rect.y + panel->rect.h <= safe.y + safe.h,
         "tier %u sheet leaves the safe area", (unsigned)list->layout.tier);
  EXPECT(panel->rect.y + panel->rect.h - last_bottom == inset,
         "tier %u sheet bottom inset %d != side inset %d",
         (unsigned)list->layout.tier,
         (int)(panel->rect.y + panel->rect.h - last_bottom), (int)inset);
}

static void run_detail_watch_state_tests(void) {
  MpxApp app;
  MpxDrawList list;
  MpxAppConfig cfg = {"gamecube", "gc-01", MPX_TIER_4,
                      UINT64_C(24) * 1024u * 1024u};
  EXPECT(mpx_app_init(&app, &cfg, 1000u) == MPX_OK, "init detail watch test");
  EXPECT(mpx_app_set_screen(&app, MPX_SCREEN_HOME) == MPX_OK, "enter home");

  MpxCatalogShelf *movies = &app.shelves[0];
  movies->kind = MPX_MEDIA_MOVIE;
  strcpy(movies->heading, "Movies");
  strcpy(movies->section_key, "1");
  movies->pinned = true;
  movies->item_count = 1u;

  MpxCatalogItem *it = &movies->items[0];
  memset(it, 0, sizeof(*it));
  it->kind = MPX_MEDIA_MOVIE;
  it->duration_ms = 6000000u;
  strcpy(it->title, "Solaris Drift");
  strcpy(it->subtitle, "2026 \xC2\xB7 1h 40m");
  strcpy(it->metadata, "2026 \xC2\xB7 1h 40m");
  strcpy(it->rating_key, "101");

  MpxInputState accept = {.buttons_pressed = MPX_BTN_ACCEPT};
  MpxInputState down = {.buttons_pressed = MPX_BTN_DOWN};
  MpxInputState back = {.buttons_pressed = MPX_BTN_BACK};

  /* 1. Unwatched item with 0 progress -> only Mark Watched. */
  it->watched = false;
  it->view_offset_ms = 0u;
  it->progress_pct = 0u;
  EXPECT(mpx_app_tick(&app, &accept, 1016u) == MPX_OK &&
             app.screen == MPX_SCREEN_DETAIL,
         "open detail for unwatched item");
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK &&
             mpx_drawlist_validate_safe_area(&list) == MPX_OK,
         "render detail for unwatched item");
  EXPECT(has_room_label(&list, "Mark Watched") &&
             !has_room_label(&list, "Mark Unwatched"),
         "unwatched 0-progress item shows only Mark Watched");
  EXPECT(mpx_app_tick(&app, &back, 1032u) == MPX_OK &&
             app.screen == MPX_SCREEN_HOME,
         "return home from unwatched detail");

  /* 2. Partially watched item (watched == false, view_offset_ms & progress > 0)
   *    on a library shelf AND Continue Watching (max 7 detail options) ->
   *    shows BOTH Mark Watched and Mark Unwatched, and invoking Mark Unwatched
   *    emits MPX_HISTORY_UNWATCHED and clears progress via apply_history. */
  it->watched = false;
  it->view_offset_ms = 1800000u;
  it->progress_pct = 30u;
  strcpy(it->metadata, "2026 \xC2\xB7 1h 40m \xC2\xB7 1h 10m left");
  MpxCatalogShelf *cont = &app.shelves[MPX_APP_CONTINUE_SHELF];
  cont->kind = MPX_MEDIA_MOVIE;
  strcpy(cont->heading, "Continue Watching");
  cont->items[0] = *it;
  cont->item_count = 1u;

  EXPECT(mpx_app_tick(&app, &accept, 1048u) == MPX_OK &&
             app.screen == MPX_SCREEN_DETAIL,
         "open detail for partially watched item");
  EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK &&
             mpx_drawlist_validate_safe_area(&list) == MPX_OK,
         "render 7-option detail within Tier 4 CRT safe area");
  EXPECT(has_room_label(&list, "Resume") &&
             has_room_label(&list, "Start Watch Together") &&
             has_room_label(&list, "Unpin Library") &&
             has_room_label(&list, "Mark Watched") &&
             has_room_label(&list, "Mark Unwatched") &&
             has_room_label(&list, "Remove from Continue Watching") &&
             has_room_label(&list, "Back to Library"),
         "partially watched item renders all 7 detail options");
  const MpxTier tiers[] = {MPX_TIER_1, MPX_TIER_2, MPX_TIER_3, MPX_TIER_4};
  for (size_t i = 0u; i < sizeof(tiers) / sizeof(tiers[0]); ++i) {
    app.tier = tiers[i];
    EXPECT(mpx_app_render(&app, &list, 16667u) == MPX_OK &&
               mpx_drawlist_validate_safe_area(&list) == MPX_OK,
           "render longest detail menu, tier %u", (unsigned)tiers[i]);
    expect_detail_sheet_hugs_rows(&list, MPX_APP_DETAIL_OPTIONS);
  }
  /* Options: 0=Resume, 1=Room, 2=Unpin, 3=Mark Watched, 4=Mark Unwatched */
  for (unsigned i = 0u; i < 4u; ++i)
    EXPECT(mpx_app_tick(&app, &down, 1064u + i * 16u) == MPX_OK,
           "navigate to Mark Unwatched");
  EXPECT(mpx_app_tick(&app, &accept, 1140u) == MPX_OK &&
             app.history_request == MPX_HISTORY_UNWATCHED,
         "invoking Mark Unwatched on partial item emits MPX_HISTORY_UNWATCHED");
  app.history_request = MPX_HISTORY_NONE;
  mpx_app_apply_history(&app, it->rating_key, MPX_HISTORY_UNWATCHED);
  EXPECT(!it->watched && it->view_offset_ms == 0u && it->progress_pct == 0u &&
             strcmp(it->metadata, it->subtitle) == 0 && cont->item_count == 0u,
         "apply_history(MPX_HISTORY_UNWATCHED) clears progress and Continue");
  EXPECT(mpx_app_tick(&app, &back, 1156u) == MPX_OK &&
             app.screen == MPX_SCREEN_HOME,
         "return home from partial detail");

  /* Clearing an episode drops only the remaining time, never the show title
   * (its metadata is not its subtitle plus a suffix). */
  strcpy(it->subtitle, "S01E02 \xC2\xB7 1h 40m");
  strcpy(it->metadata,
         "Night Kitchen \xC2\xB7 S01E02 \xC2\xB7 1h 10m left");
  it->view_offset_ms = 1800000u;
  mpx_app_apply_history(&app, it->rating_key, MPX_HISTORY_UNWATCHED);
  EXPECT(strcmp(it->metadata, "Night Kitchen \xC2\xB7 S01E02") == 0 &&
             it->view_offset_ms == 0u,
         "episode metadata after unwatched: '%s'", it->metadata);

  /* 3. Partially watched with progress_pct > 0 only (view_offset_ms == 0). */
  it->watched = false;
  it->view_offset_ms = 0u;
  it->progress_pct = 20u;
  EXPECT(mpx_app_tick(&app, &accept, 1172u) == MPX_OK &&
             mpx_app_render(&app, &list, 16667u) == MPX_OK,
         "render detail for progress_pct-only item");
  EXPECT(has_room_label(&list, "Mark Watched") &&
             has_room_label(&list, "Mark Unwatched"),
         "progress_pct-only partial item offers both Mark Watched and Unwatched");
  EXPECT(mpx_app_tick(&app, &back, 1188u) == MPX_OK,
         "return home from progress_pct-only detail");

  /* 4. Fully watched item -> only Mark Unwatched. */
  it->watched = true;
  it->view_offset_ms = 0u;
  it->progress_pct = 0u;
  EXPECT(mpx_app_tick(&app, &accept, 1204u) == MPX_OK &&
             mpx_app_render(&app, &list, 16667u) == MPX_OK &&
             mpx_drawlist_validate_safe_area(&list) == MPX_OK,
         "render detail for fully watched item");
  EXPECT(!has_room_label(&list, "Mark Watched") &&
             has_room_label(&list, "Mark Unwatched"),
         "fully watched item shows only Mark Unwatched");

  printf("  [PASS] Detail menu watch-state options (unwatched, partial, watched)\n");
}

int main(int argc, char **argv) {
  const char *vectors_path =
      argc > 1 ? argv[1] : "spec/conformance/syncplay.vectors.json";

  char *raw = NULL;
  size_t raw_len = 0;
  if (!read_file_all(vectors_path, &raw, &raw_len)) {
    fprintf(stderr, "FATAL: failed to read %s\n", vectors_path);
    return 1;
  }

  printf("Running mpx-core C11 conformance & draw-list suite (%s)\n",
         vectors_path);
  JsonCursor root = {raw, raw + raw_len};
  run_syncplay_vectors(root);
  run_leader_vectors(root);
  run_drawlist_and_layout_tests();
  run_perf_json_test();
  run_http_and_extractors_tests();
  run_hls_tests();
  run_atlas_tests();
  run_past_the_end_test();
  run_app_controller_tests();
  run_detail_watch_state_tests();
  run_live_mode_parity_sweep_tests();
  run_jpeg_tests();
  run_sidebar_tests();
  run_artwork_tests();
  run_artwork_pool_tests();
  run_tier4_nav_tests();
  run_fb_render_tests();

  free(raw);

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
