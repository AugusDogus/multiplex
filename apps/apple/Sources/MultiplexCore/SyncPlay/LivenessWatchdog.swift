import Foundation

/// Configuration for the SyncPlay silent-blackhole liveness watchdog.
public struct SyncPlayLivenessConfig: Sendable, Equatable {
    /// Idle duration without inbound frames before sending a `Ping` probe.
    public let idlePingMs: UInt64
    /// Duration after sending `Ping` to wait for any inbound frame before closing the socket.
    public let pongTimeoutMs: UInt64

    public init(
        idlePingMs: UInt64 = SyncPlayLivenessWatchdog.defaultIdlePingMs,
        pongTimeoutMs: UInt64 = SyncPlayLivenessWatchdog.defaultPongTimeoutMs
    ) {
        self.idlePingMs = idlePingMs
        self.pongTimeoutMs = pongTimeoutMs
    }

    public static let standard = SyncPlayLivenessConfig()
}

/// Pure, deterministic liveness watchdog for detecting silent WebSocket blackholes
/// (dead links with no inbound frames and no TCP FIN/RST).
///
/// Two-stage state machine:
/// 1. `.healthy(lastInboundMs:)`: once `nowMs - lastInboundMs >= idlePingMs`, `poll(nowMs:)`
///    transitions to `.awaitingPong(pingSentAtMs: nowMs)` and returns `.sendPing`.
/// 2. `.awaitingPong(pingSentAtMs:)`: once `nowMs - pingSentAtMs >= pongTimeoutMs`,
///    `poll(nowMs:)` transitions to `.timedOut` and returns `.timedOut`.
///
/// Any inbound frame while `.healthy` or `.awaitingPong` returns the watchdog to `.healthy`.
/// Backward clock jumps clamp elapsed time to `0` and never underflow.
public struct SyncPlayLivenessWatchdog: Sendable, Equatable {
    public static let defaultIdlePingMs: UInt64 = 15_000
    public static let defaultPongTimeoutMs: UInt64 = 5_000

    public enum Action: Sendable, Equatable {
        case none
        case sendPing
        case timedOut
    }

    public enum State: Sendable, Equatable {
        case healthy(lastInboundMs: UInt64)
        case awaitingPong(pingSentAtMs: UInt64)
        case timedOut
    }

    public let idlePingMs: UInt64
    public let pongTimeoutMs: UInt64
    public private(set) var state: State

    public init(
        idlePingMs: UInt64 = SyncPlayLivenessWatchdog.defaultIdlePingMs,
        pongTimeoutMs: UInt64 = SyncPlayLivenessWatchdog.defaultPongTimeoutMs,
        startedAtMs: UInt64 = 0
    ) {
        self.idlePingMs = idlePingMs
        self.pongTimeoutMs = pongTimeoutMs
        self.state = .healthy(lastInboundMs: startedAtMs)
    }

    public init(config: SyncPlayLivenessConfig, startedAtMs: UInt64 = 0) {
        self.init(
            idlePingMs: config.idlePingMs,
            pongTimeoutMs: config.pongTimeoutMs,
            startedAtMs: startedAtMs
        )
    }

    /// Total silence budget (`idlePingMs + pongTimeoutMs`), saturating on overflow.
    public var totalTimeoutMs: UInt64 {
        idlePingMs.addingReportingOverflow(pongTimeoutMs).overflow ? .max : idlePingMs + pongTimeoutMs
    }

    /// Records any inbound frame as proof of socket liveness.
    /// Does not revive a watchdog that has already timed out; call `reset(nowMs:)` on reconnect.
    public mutating func recordInbound(nowMs: UInt64) {
        switch state {
        case let .healthy(lastInboundMs):
            state = .healthy(lastInboundMs: max(lastInboundMs, nowMs))
        case let .awaitingPong(pingSentAtMs):
            state = .healthy(lastInboundMs: max(pingSentAtMs, nowMs))
        case .timedOut:
            break
        }
    }

    /// Resets the watchdog to `.healthy` for a newly connected socket.
    public mutating func reset(nowMs: UInt64) {
        state = .healthy(lastInboundMs: nowMs)
    }

    /// Evaluates elapsed silence at `nowMs` and returns the next liveness action.
    public mutating func poll(nowMs: UInt64) -> Action {
        switch state {
        case let .healthy(lastInboundMs):
            let elapsed = nowMs >= lastInboundMs ? nowMs - lastInboundMs : 0
            guard elapsed >= idlePingMs else { return .none }
            state = .awaitingPong(pingSentAtMs: nowMs)
            return .sendPing

        case let .awaitingPong(pingSentAtMs):
            let elapsed = nowMs >= pingSentAtMs ? nowMs - pingSentAtMs : 0
            guard elapsed >= pongTimeoutMs else { return .none }
            state = .timedOut
            return .timedOut

        case .timedOut:
            return .timedOut
        }
    }

    /// Timestamp (ms) of the next transition deadline, or `nil` once `.timedOut`.
    public func nextDeadlineMs() -> UInt64? {
        switch state {
        case let .healthy(lastInboundMs):
            return lastInboundMs.addingReportingOverflow(idlePingMs).overflow ? .max : lastInboundMs + idlePingMs
        case let .awaitingPong(pingSentAtMs):
            return pingSentAtMs.addingReportingOverflow(pongTimeoutMs).overflow ? .max : pingSentAtMs + pongTimeoutMs
        case .timedOut:
            return nil
        }
    }
}
