use std::collections::VecDeque;

use mpx_protocol::{ChatMessage, ReactionEvent};

/// Bounded, deduplicated Watch Together chat ring buffer and ephemeral reaction stream.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SocialLog {
    max_messages: usize,
    max_reactions: usize,
    messages: VecDeque<ChatMessage>,
    reactions: VecDeque<ReactionEvent>,
}

impl SocialLog {
    #[must_use]
    pub fn new(max_messages: usize, max_reactions: usize) -> Self {
        Self {
            max_messages,
            max_reactions,
            messages: VecDeque::with_capacity(max_messages),
            reactions: VecDeque::with_capacity(max_reactions),
        }
    }

    /// Inserts a chat message if its `id` is not already present in the ring.
    /// Evicts the oldest message when at capacity. Returns `true` if inserted.
    pub fn push_chat(&mut self, message: ChatMessage) -> bool {
        if self.max_messages == 0 {
            return false;
        }
        if self
            .messages
            .iter()
            .any(|existing| existing.id == message.id)
        {
            return false;
        }
        if self.messages.len() == self.max_messages {
            self.messages.pop_front();
        }
        self.messages.push_back(message);
        true
    }

    /// Inserts an ephemeral reaction burst if its `id` is not already present.
    /// Evicts the oldest reaction when at capacity. Returns `true` if inserted.
    pub fn push_reaction(&mut self, reaction: ReactionEvent) -> bool {
        if self.max_reactions == 0 {
            return false;
        }
        if self
            .reactions
            .iter()
            .any(|existing| existing.id == reaction.id)
        {
            return false;
        }
        if self.reactions.len() == self.max_reactions {
            self.reactions.pop_front();
        }
        self.reactions.push_back(reaction);
        true
    }

    /// Removes ephemeral reactions whose `expires_at_ms` has passed at `now_ms`.
    pub fn prune_expired_reactions(&mut self, now_ms: u64) {
        self.reactions
            .retain(|reaction| reaction.expires_at_ms.is_none_or(|exp| exp > now_ms));
    }

    #[must_use]
    pub fn messages(&self) -> &VecDeque<ChatMessage> {
        &self.messages
    }

    #[must_use]
    pub fn reactions(&self) -> &VecDeque<ReactionEvent> {
        &self.reactions
    }

    #[must_use]
    pub fn last_reaction(&self) -> Option<&ReactionEvent> {
        self.reactions.back()
    }
}
