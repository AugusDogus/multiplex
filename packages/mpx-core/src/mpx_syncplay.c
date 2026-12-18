#include "mpx_core.h"

#include <string.h>

static void copy_cstr(char *dst, size_t dst_cap, const char *src) {
  if (dst == NULL || dst_cap == 0) {
    return;
  }
  if (src == NULL) {
    dst[0] = '\0';
    return;
  }
  size_t i = 0;
  for (; i + 1 < dst_cap && src[i] != '\0'; ++i) {
    dst[i] = src[i];
  }
  dst[i] = '\0';
}

MpxDriftConfig mpx_drift_config_default(void) {
  MpxDriftConfig cfg;
  cfg.soft_threshold_ms = 40u;
  cfg.hard_seek_threshold_ms = 400u;
  cfg.min_rate_milli = 970;
  cfg.max_rate_milli = 1030;
  return cfg;
}

MpxStatus mpx_sync_init(MpxSyncState *state, const char *local_device_id,
                        uint64_t command_id, bool paused, uint64_t position_ms,
                        uint64_t last_update_ms, MpxDriftConfig drift) {
  if (state == NULL || local_device_id == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(state, 0, sizeof(*state));
  copy_cstr(state->local_device_id, sizeof(state->local_device_id),
            local_device_id);
  state->command_id = command_id;
  state->paused = paused;
  state->position_ms = position_ms;
  state->last_update_ms = last_update_ms;
  state->rate_milli = 1000;
  state->drift = drift;
  return MPX_OK;
}

static uint64_t project_local_position_ms(const MpxSyncState *state,
                                          uint64_t now_ms) {
  if (state->paused || now_ms <= state->last_update_ms) {
    return state->position_ms;
  }
  uint64_t elapsed = now_ms - state->last_update_ms;
  if (UINT64_MAX - state->position_ms < elapsed) {
    return UINT64_MAX;
  }
  return state->position_ms + elapsed;
}

static int32_t compute_nudge_rate_milli(const MpxDriftConfig *drift,
                                        int64_t drift_ms, uint64_t abs_drift) {
  uint64_t span = drift->hard_seek_threshold_ms > 0u
                      ? (uint64_t)drift->hard_seek_threshold_ms
                      : 1u;
  uint64_t clamped_abs = abs_drift > span ? span : abs_drift;
  int32_t rate = 1000;

  if (drift_ms >= 0) {
    int64_t max_delta = (int64_t)(drift->max_rate_milli - 1000);
    int64_t delta = (max_delta * (int64_t)clamped_abs) / (int64_t)span;
    if (delta == 0 && max_delta > 0) {
      delta = 1;
    }
    rate = (int32_t)(1000 + delta);
  } else {
    int64_t min_delta = (int64_t)(1000 - drift->min_rate_milli);
    int64_t delta = (min_delta * (int64_t)clamped_abs) / (int64_t)span;
    if (delta == 0 && min_delta > 0) {
      delta = 1;
    }
    rate = (int32_t)(1000 - delta);
  }

  if (rate < drift->min_rate_milli) {
    rate = drift->min_rate_milli;
  }
  if (rate > drift->max_rate_milli) {
    rate = drift->max_rate_milli;
  }
  return rate;
}

MpxSyncOutcome mpx_sync_apply(MpxSyncState *state, const MpxSyncEvent *event) {
  MpxSyncOutcome out;
  memset(&out, 0, sizeof(out));

  if (state == NULL || event == NULL) {
    out.accepted = false;
    out.status = MPX_ERR_INVALID_ARG;
    out.action = MPX_SYNC_ACTION_NONE;
    return out;
  }

  if (event->kind == MPX_SYNC_EVT_REMOTE_STATE) {
    bool is_self = strcmp(event->from_device_id, state->local_device_id) == 0;
    if (is_self && event->command_id <= state->command_id) {
      out.accepted = false;
      out.status = MPX_ERR_SELF_ECHO;
      out.command_id = state->command_id;
      out.position_ms = state->position_ms;
      out.rate_milli = state->rate_milli;
      out.paused = state->paused;
      out.action = MPX_SYNC_ACTION_NONE;
      return out;
    }
    if (event->command_id <= state->command_id) {
      out.accepted = false;
      out.status = MPX_ERR_STALE_COMMAND;
      out.command_id = state->command_id;
      out.position_ms = state->position_ms;
      out.rate_milli = state->rate_milli;
      out.paused = state->paused;
      out.action = MPX_SYNC_ACTION_NONE;
      return out;
    }

    uint64_t projected = project_local_position_ms(state, event->now_ms);
    int64_t drift_ms = 0;
    uint64_t abs_drift = 0;

    if (event->position_ms >= projected) {
      abs_drift = event->position_ms - projected;
      drift_ms = abs_drift > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)abs_drift;
    } else {
      abs_drift = projected - event->position_ms;
      drift_ms = abs_drift > (uint64_t)INT64_MAX ? -INT64_MAX : -(int64_t)abs_drift;
    }

    MpxSyncAction action = MPX_SYNC_ACTION_NONE;
    int32_t next_rate = 1000;

    if (state->paused != event->paused) {
      action = MPX_SYNC_ACTION_HARD_SEEK;
    } else if (event->paused) {
      action = abs_drift > 0u ? MPX_SYNC_ACTION_HARD_SEEK : MPX_SYNC_ACTION_NONE;
    } else if (abs_drift > (uint64_t)state->drift.hard_seek_threshold_ms) {
      action = MPX_SYNC_ACTION_HARD_SEEK;
    } else if (abs_drift > (uint64_t)state->drift.soft_threshold_ms) {
      action = MPX_SYNC_ACTION_SOFT_NUDGE;
      next_rate = compute_nudge_rate_milli(&state->drift, drift_ms, abs_drift);
    } else {
      action = MPX_SYNC_ACTION_NONE;
    }

    state->command_id = event->command_id;
    state->paused = event->paused;
    state->position_ms = event->position_ms;
    state->last_update_ms = event->now_ms;
    state->rate_milli = next_rate;

    out.accepted = true;
    out.status = MPX_OK;
    out.command_id = state->command_id;
    out.position_ms = state->position_ms;
    out.rate_milli = state->rate_milli;
    out.drift_ms = drift_ms;
    out.paused = state->paused;
    out.action = action;
    return out;
  }

  /* Local seek / pause / play increments command counter monotonically */
  if (state->command_id < UINT64_MAX) {
    state->command_id += 1u;
  }
  if (event->kind == MPX_SYNC_EVT_LOCAL_PAUSE) {
    state->paused = true;
  } else if (event->kind == MPX_SYNC_EVT_LOCAL_PLAY) {
    state->paused = false;
  }
  state->position_ms = event->position_ms;
  state->last_update_ms = event->now_ms;
  state->rate_milli = 1000;

  out.accepted = true;
  out.status = MPX_OK;
  out.command_id = state->command_id;
  out.position_ms = state->position_ms;
  out.rate_milli = state->rate_milli;
  out.drift_ms = 0;
  out.paused = state->paused;
  out.action = MPX_SYNC_ACTION_BROADCAST;
  return out;
}

const char *mpx_sync_action_name(MpxSyncAction action) {
  switch (action) {
  case MPX_SYNC_ACTION_NONE:
    return "none";
  case MPX_SYNC_ACTION_SOFT_NUDGE:
    return "soft_nudge";
  case MPX_SYNC_ACTION_HARD_SEEK:
    return "hard_seek";
  case MPX_SYNC_ACTION_BROADCAST:
    return "broadcast";
  default:
    return "none";
  }
}

static bool leader_comes_before(const MpxParticipant *a,
                                const MpxParticipant *b) {
  if (a->can_create_room != b->can_create_room) {
    return a->can_create_room && !b->can_create_room;
  }
  if (a->plex_user_id != b->plex_user_id) {
    return a->plex_user_id < b->plex_user_id;
  }
  return strcmp(a->device_id, b->device_id) < 0;
}

size_t mpx_elect_leaders(const MpxParticipant *participants, size_t count,
                         size_t *out_indices, size_t max_out) {
  if (participants == NULL || out_indices == NULL || max_out == 0) {
    return 0;
  }

  size_t out_count = 0;
  for (size_t i = 0; i < count && out_count < max_out; ++i) {
    if (!participants[i].is_present) {
      continue;
    }

    size_t pos = out_count;
    while (pos > 0 &&
           leader_comes_before(&participants[i],
                               &participants[out_indices[pos - 1]])) {
      out_indices[pos] = out_indices[pos - 1];
      --pos;
    }
    out_indices[pos] = i;
    ++out_count;
  }

  return out_count;
}

uint64_t mpx_leader_failover_delay_ms(size_t rank, uint32_t create_stagger_ms) {
  return (uint64_t)rank * (uint64_t)create_stagger_ms;
}
