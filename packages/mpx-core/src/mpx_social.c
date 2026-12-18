#include "mpx_core.h"

#include <string.h>

MpxStatus mpx_social_init(MpxSocialRing *ring, size_t max_messages,
                          size_t max_reactions) {
  if (ring == NULL) {
    return MPX_ERR_INVALID_ARG;
  }
  memset(ring, 0, sizeof(*ring));
  ring->chat_capacity =
      max_messages > MPX_SOCIAL_MAX_CHAT ? MPX_SOCIAL_MAX_CHAT : max_messages;
  ring->reaction_capacity = max_reactions > MPX_SOCIAL_MAX_REACTIONS
                                ? MPX_SOCIAL_MAX_REACTIONS
                                : max_reactions;
  return MPX_OK;
}

bool mpx_social_push_chat(MpxSocialRing *ring, const MpxChatMessage *message) {
  if (ring == NULL || message == NULL || ring->chat_capacity == 0) {
    return false;
  }

  for (size_t i = 0; i < ring->chat_count; ++i) {
    size_t idx = (ring->chat_head + i) % ring->chat_capacity;
    if (strncmp(ring->chats[idx].id, message->id, MPX_MSG_ID_MAX) == 0) {
      return false;
    }
  }

  size_t insert_idx = 0;
  if (ring->chat_count < ring->chat_capacity) {
    insert_idx = (ring->chat_head + ring->chat_count) % ring->chat_capacity;
    ring->chat_count += 1;
  } else {
    insert_idx = ring->chat_head;
    ring->chat_head = (ring->chat_head + 1) % ring->chat_capacity;
  }

  ring->chats[insert_idx] = *message;
  ring->chats[insert_idx].id[MPX_MSG_ID_MAX - 1] = '\0';
  ring->chats[insert_idx].author[MPX_AUTHOR_MAX - 1] = '\0';
  ring->chats[insert_idx].body[MPX_BODY_MAX - 1] = '\0';
  return true;
}

bool mpx_social_push_reaction(MpxSocialRing *ring,
                              const MpxReactionEvent *reaction) {
  if (ring == NULL || reaction == NULL || ring->reaction_capacity == 0) {
    return false;
  }

  for (size_t i = 0; i < ring->reaction_count; ++i) {
    size_t idx = (ring->reaction_head + i) % ring->reaction_capacity;
    if (strncmp(ring->reactions[idx].id, reaction->id, MPX_MSG_ID_MAX) == 0) {
      return false;
    }
  }

  size_t insert_idx = 0;
  if (ring->reaction_count < ring->reaction_capacity) {
    insert_idx =
        (ring->reaction_head + ring->reaction_count) % ring->reaction_capacity;
    ring->reaction_count += 1;
  } else {
    insert_idx = ring->reaction_head;
    ring->reaction_head = (ring->reaction_head + 1) % ring->reaction_capacity;
  }

  ring->reactions[insert_idx] = *reaction;
  ring->reactions[insert_idx].id[MPX_MSG_ID_MAX - 1] = '\0';
  ring->reactions[insert_idx].emoji[MPX_EMOJI_MAX - 1] = '\0';
  return true;
}

size_t mpx_social_chat_count(const MpxSocialRing *ring) {
  if (ring == NULL) {
    return 0;
  }
  return ring->chat_count;
}

const MpxChatMessage *mpx_social_chat_at(const MpxSocialRing *ring,
                                         size_t oldest_index) {
  if (ring == NULL || ring->chat_capacity == 0 ||
      oldest_index >= ring->chat_count) {
    return NULL;
  }
  size_t idx = (ring->chat_head + oldest_index) % ring->chat_capacity;
  return &ring->chats[idx];
}

const MpxReactionEvent *mpx_social_last_reaction(const MpxSocialRing *ring) {
  if (ring == NULL || ring->reaction_capacity == 0 ||
      ring->reaction_count == 0) {
    return NULL;
  }
  size_t idx = (ring->reaction_head + ring->reaction_count - 1) %
               ring->reaction_capacity;
  return &ring->reactions[idx];
}
