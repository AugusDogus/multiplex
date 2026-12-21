import Foundation

/// Deterministic state machine for 1-click Watch Together invite copy confirmation:
/// drives both inline button confirmation (`checkmark` + `"Copied"`) and the non-blocking
/// toast pill (`"Invite link copied"`), using a monotonic generation token so rapid re-taps
/// cancel stale auto-dismiss timers without prematurely hiding fresh feedback.
public struct CopyFeedbackState: Sendable, Equatable {
    public static let defaultDurationMs: UInt64 = 2_000
    public static let defaultToastMessage = "Invite link copied"

    public private(set) var generation: UInt64 = 0
    public private(set) var isCopied: Bool = false
    public private(set) var copiedText: String?
    public private(set) var toastMessage: String?

    public init() {}

    /// Records a copy action and returns the new generation token used to guard auto-reset.
    @discardableResult
    public mutating func markCopied(
        text: String,
        toastMessage: String = Self.defaultToastMessage
    ) -> UInt64 {
        generation &+= 1
        isCopied = true
        copiedText = text
        self.toastMessage = toastMessage
        return generation
    }

    /// Clears confirmation only when `token` matches the latest copy generation, preventing
    /// an earlier timer from dismissing a newer confirmation prematurely.
    @discardableResult
    public mutating func expire(generation token: UInt64) -> Bool {
        guard token == generation, isCopied else { return false }
        reset()
        return true
    }

    /// Immediately clears confirmation state (for example when leaving a room).
    public mutating func reset() {
        isCopied = false
        copiedText = nil
        toastMessage = nil
    }
}
