import Foundation

/// Watch Together chat message.
public struct ChatMessage: Sendable, Equatable, Identifiable {
    public let id: String
    public let userID: UInt64?
    public let author: String
    public let body: String
    public let sentAtMs: UInt64

    public init(id: String, userID: UInt64?, author: String, body: String, sentAtMs: UInt64) {
        self.id = id
        self.userID = userID
        self.author = author
        self.body = body
        self.sentAtMs = sentAtMs
    }
}

/// Ephemeral Watch Together reaction burst.
public struct Reaction: Sendable, Equatable, Identifiable {
    public let id: String
    public let userID: UInt64?
    public let author: String
    public let emoji: String
    public let sentAtMs: UInt64
    public let expiresAtMs: UInt64?

    public init(id: String, userID: UInt64?, author: String, emoji: String, sentAtMs: UInt64, expiresAtMs: UInt64? = nil) {
        self.id = id
        self.userID = userID
        self.author = author
        self.emoji = emoji
        self.sentAtMs = sentAtMs
        self.expiresAtMs = expiresAtMs
    }
}

/// Bounded, id-deduplicated, ordered chat ring and reaction stream.
public struct SocialLog: Sendable, Equatable {
    public let maxMessages: Int
    public let maxReactions: Int
    public private(set) var messages: [ChatMessage] = []
    public private(set) var reactions: [Reaction] = []

    public init(maxMessages: Int, maxReactions: Int) {
        self.maxMessages = max(0, maxMessages)
        self.maxReactions = max(0, maxReactions)
    }

    /// Inserts unless the id is already present; evicts the oldest at capacity.
    /// Returns `true` when inserted, so callers can detect replays.
    @discardableResult
    public mutating func push(_ message: ChatMessage) -> Bool {
        guard maxMessages > 0, !messages.contains(where: { $0.id == message.id }) else { return false }
        if messages.count == maxMessages { messages.removeFirst() }
        messages.append(message)
        return true
    }

    @discardableResult
    public mutating func push(_ reaction: Reaction) -> Bool {
        guard maxReactions > 0, !reactions.contains(where: { $0.id == reaction.id }) else { return false }
        if reactions.count == maxReactions { reactions.removeFirst() }
        reactions.append(reaction)
        return true
    }

    /// Drops reactions whose `expiresAtMs` has passed at `nowMs`.
    public mutating func pruneExpiredReactions(at nowMs: UInt64) {
        reactions.removeAll { reaction in reaction.expiresAtMs.map { $0 <= nowMs } ?? false }
    }

    public var lastReaction: Reaction? { reactions.last }
}
