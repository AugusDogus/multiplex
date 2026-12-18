package gg.multiplex.core.syncplay

data class ChatMessage(
    val id: String,
    val userId: Long?,
    val author: String,
    val body: String,
    val sentAtMs: Long,
)

data class Reaction(
    val id: String,
    val userId: Long?,
    val author: String,
    val emoji: String,
    val sentAtMs: Long,
    val expiresAtMs: Long? = null,
)

/**
 * Bounded, id-deduplicated Watch Together chat ring and ephemeral reaction stream. Appending a
 * duplicate returns the same instance, so callers can detect replays by identity.
 */
data class SocialLog(
    val maxMessages: Int,
    val maxReactions: Int,
    val messages: List<ChatMessage> = emptyList(),
    val reactions: List<Reaction> = emptyList(),
    private val seenReactionIds: List<String> = emptyList(),
) {
    val lastReaction: Reaction? get() = reactions.lastOrNull()

    fun pushChat(message: ChatMessage): SocialLog {
        if (maxMessages <= 0 || messages.any { it.id == message.id }) return this
        return copy(messages = (messages + message).takeLast(maxMessages))
    }

    /** Reactions dedupe against a longer id history than they keep, so replays never re-burst. */
    fun pushReaction(reaction: Reaction): SocialLog {
        if (maxReactions <= 0 || reaction.id in seenReactionIds) return this
        return copy(
            reactions = (reactions + reaction).takeLast(maxReactions),
            seenReactionIds = (seenReactionIds + reaction.id).takeLast(maxReactions * 4),
        )
    }

    fun pruneExpiredReactions(nowMs: Long): SocialLog =
        copy(reactions = reactions.filter { reaction -> reaction.expiresAtMs?.let { it > nowMs } ?: true })
}
