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
  state->authority = MPX_AUTH_CONFIRMED;
  state->command_id = command_id;
  state->paused = paused;
  state->position_ms = position_ms;
  state->last_update_ms = last_update_ms;
  state->rate_milli = 1000;
  state->playback_rate = 1.0;
  state->drift = drift;
  return MPX_OK;
}

void mpx_sync_set_authority(MpxSyncState *state, MpxSyncAuthority authority) {
  if (state == NULL) {
    return;
  }
  if (authority == MPX_AUTH_CLAIMED && state->authority == MPX_AUTH_CONFIRMED) {
    state->confirmed_command_id = state->command_id;
    state->confirmed_position_ms = state->position_ms;
    state->confirmed_update_ms = state->last_update_ms;
    state->confirmed_playback_rate = state->playback_rate;
    state->confirmed_paused = state->paused;
  }
  state->authority = authority;
}

static int32_t rate_to_milli(double rate) {
  if (rate <= 0.0) {
    return 0;
  }
  return (int32_t)(rate * 1000.0 + 0.5);
}

void mpx_sync_rollback_unacked(MpxSyncState *state) {
  if (!state || state->authority != MPX_AUTH_CLAIMED)
    return;
  state->command_id = state->confirmed_command_id;
  state->position_ms = state->confirmed_position_ms;
  state->last_update_ms = state->confirmed_update_ms;
  state->playback_rate = state->confirmed_playback_rate;
  state->rate_milli = rate_to_milli(state->playback_rate);
  state->paused = state->confirmed_paused;
  state->authority = MPX_AUTH_CONFIRMED;
}

uint64_t mpx_sync_projected_position_ms(const MpxSyncState *state,
                                        uint64_t now_ms) {
  if (state == NULL) {
    return 0u;
  }
  if (state->paused || now_ms <= state->last_update_ms) {
    return state->position_ms;
  }
  uint64_t elapsed = now_ms - state->last_update_ms;
  if (UINT64_MAX - state->position_ms < elapsed) {
    return UINT64_MAX;
  }
  return state->position_ms + elapsed;
}

void mpx_sync_send_again(MpxSyncState *state, uint64_t now_ms) {
  if (!state)
    return;
  state->position_ms = mpx_sync_projected_position_ms(state, now_ms);
  state->last_update_ms = now_ms;
}

void mpx_sync_give_up_unanswered(MpxSyncState *state, uint64_t now_ms,
                                 uint64_t command_id) {
  if (!state || state->authority != MPX_AUTH_CLAIMED ||
      command_id > state->command_id || now_ms < state->last_update_ms ||
      now_ms - state->last_update_ms < MPX_SYNC_CLAIM_WAIT_MS)
    return;
  state->command_id = command_id;
  state->authority = MPX_AUTH_CONFIRMED;
}

static double compute_nudge_rate(const MpxDriftConfig *drift, int64_t drift_ms,
                                 uint64_t abs_drift) {
  double span = drift->hard_seek_threshold_ms > 0u
                    ? (double)drift->hard_seek_threshold_ms
                    : 1.0;
  double ratio = (double)abs_drift / span;
  if (ratio < 0.0) {
    ratio = 0.0;
  } else if (ratio > 1.0) {
    ratio = 1.0;
  }

  double min_rate = (double)drift->min_rate_milli / 1000.0;
  double max_rate = (double)drift->max_rate_milli / 1000.0;
  double candidate = 1.0;
  if (drift_ms >= 0) {
    candidate = 1.0 + (max_rate - 1.0) * ratio;
  } else {
    candidate = 1.0 - (1.0 - min_rate) * ratio;
  }

  if (candidate < min_rate) {
    candidate = min_rate;
  }
  if (candidate > max_rate) {
    candidate = max_rate;
  }
  return candidate;
}

MpxSyncOutcome mpx_sync_apply(MpxSyncState *state, const MpxSyncEvent *event) {
  MpxSyncOutcome out;
  memset(&out, 0, sizeof(out));

  if (state == NULL || event == NULL) {
    out.accepted = false;
    out.status = MPX_ERR_INVALID_ARG;
    out.playback_rate = 1.0;
    out.rate_milli = 1000;
    out.action = MPX_SYNC_ACTION_NONE;
    return out;
  }

  if (event->kind == MPX_SYNC_EVT_REMOTE_STATE) {
    if (event->command_id < state->command_id) {
      out.accepted = false;
      out.status = MPX_ERR_STALE_COMMAND;
      out.authority = state->authority;
      out.command_id = state->command_id;
      out.position_ms = state->position_ms;
      out.rate_milli = state->rate_milli;
      out.playback_rate = state->playback_rate;
      out.paused = state->paused;
      out.action = MPX_SYNC_ACTION_NONE;
      return out;
    }

    bool is_self = strcmp(event->from_device_id, state->local_device_id) == 0;
    bool confirming = (event->command_id == state->command_id) &&
                      (state->authority == MPX_AUTH_CLAIMED);
    state->authority = MPX_AUTH_CONFIRMED;

    if (confirming && is_self) {
      out.accepted = false;
      out.status = MPX_ERR_SELF_ECHO;
      out.authority = state->authority;
      out.command_id = state->command_id;
      out.position_ms = state->position_ms;
      out.rate_milli = state->rate_milli;
      out.playback_rate = state->playback_rate;
      out.paused = state->paused;
      out.action = MPX_SYNC_ACTION_NONE;
      return out;
    }

    uint64_t projected =
        event->has_local_position
            ? event->local_position_ms
            : mpx_sync_projected_position_ms(state, event->now_ms);
    int64_t drift_ms = 0;
    uint64_t abs_drift = 0;

    if (event->position_ms >= projected) {
      abs_drift = event->position_ms - projected;
      drift_ms =
          abs_drift > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)abs_drift;
    } else {
      abs_drift = projected - event->position_ms;
      drift_ms =
          abs_drift > (uint64_t)INT64_MAX ? -INT64_MAX : -(int64_t)abs_drift;
    }

    MpxSyncAction action = MPX_SYNC_ACTION_NONE;
    double next_rate = 1.0;

    if (state->paused != event->paused || (event->paused && abs_drift > 0u) ||
        abs_drift > (uint64_t)state->drift.hard_seek_threshold_ms) {
      action = MPX_SYNC_ACTION_HARD_SEEK;
      next_rate = 1.0;
    } else if (abs_drift > (uint64_t)state->drift.soft_threshold_ms) {
      action = MPX_SYNC_ACTION_SOFT_NUDGE;
      next_rate = compute_nudge_rate(&state->drift, drift_ms, abs_drift);
    } else {
      action = MPX_SYNC_ACTION_NONE;
      next_rate = 1.0;
    }

    state->command_id = event->command_id;
    state->paused = event->paused;
    state->position_ms = event->position_ms;
    state->last_update_ms = event->now_ms;
    state->playback_rate = next_rate;
    state->rate_milli = rate_to_milli(next_rate);

    out.accepted = true;
    out.status = MPX_OK;
    out.authority = state->authority;
    out.command_id = state->command_id;
    out.position_ms = state->position_ms;
    out.rate_milli = state->rate_milli;
    out.playback_rate = state->playback_rate;
    out.drift_ms = drift_ms;
    out.paused = state->paused;
    out.action = action;
    return out;
  }

  /* Local seek / pause / play increments command counter monotonically & claims authority */
  mpx_sync_set_authority(state, MPX_AUTH_CLAIMED);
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
  state->playback_rate = 1.0;
  state->rate_milli = 1000;

  out.accepted = true;
  out.status = MPX_OK;
  out.authority = state->authority;
  out.command_id = state->command_id;
  out.position_ms = state->position_ms;
  out.rate_milli = state->rate_milli;
  out.playback_rate = state->playback_rate;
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
  for (size_t i = 0; i < count; ++i) {
    if (!participants[i].is_present) {
      continue;
    }

    if (out_count < max_out) {
      size_t pos = out_count;
      while (pos > 0 &&
             leader_comes_before(&participants[i],
                                 &participants[out_indices[pos - 1]])) {
        out_indices[pos] = out_indices[pos - 1];
        --pos;
      }
      out_indices[pos] = i;
      ++out_count;
    } else if (leader_comes_before(&participants[i],
                                   &participants[out_indices[max_out - 1]])) {
      size_t pos = max_out - 1;
      while (pos > 0 &&
             leader_comes_before(&participants[i],
                                 &participants[out_indices[pos - 1]])) {
        out_indices[pos] = out_indices[pos - 1];
        --pos;
      }
      out_indices[pos] = i;
    }
  }

  return out_count;
}

uint64_t mpx_leader_failover_delay_ms(size_t rank, uint32_t create_stagger_ms) {
  return (uint64_t)rank * (uint64_t)create_stagger_ms;
}
