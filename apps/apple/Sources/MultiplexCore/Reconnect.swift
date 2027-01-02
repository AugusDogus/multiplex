import Foundation

/// What one try to open the account came to.
public enum Attempt<Value: Sendable>: Sendable {
    case opened(Value)
    /// plex.tv refused the sign-in itself. Nothing else ends the trying.
    case refused
    case failed(Unreached)
}

/// Tries until the account opens or its sign-in is refused, further apart each time.
@MainActor
public final class Reconnect<Value: Sendable> {
    /// The time, and a way to do something later. The answer of `after` cancels it.
    public struct Timer {
        let now: () -> Date
        let after: (TimeInterval, @escaping @MainActor () -> Void) -> () -> Void
    }

    private let attempt: @MainActor (Int) async -> Attempt<Value>
    private let onChange: (Reaching) -> Void
    private let onOpened: (Value) -> Void
    private let onRefused: () -> Void
    private let timer: Timer

    private var state: Reaching
    private var tries = 0
    /// The try under way was asked for. It makes the next wait no longer: whoever asks is there.
    private var isAskedFor = false
    private var held = false
    /// What waits for the hold to end.
    private var pending: (() -> Void)?
    private(set) var running: Task<Void, Never>?
    /// The try whose answer counts.
    private var current = 0
    private var cancelWait: (() -> Void)?
    private var cancelPatience: (() -> Void)?

    /// - Parameter attempt: One try, given how many failed before it. A cancelled one may answer anything.
    public init(
        _ state: Reaching,
        timer: Timer = .system,
        attempt: @escaping @MainActor (Int) async -> Attempt<Value>,
        onChange: @escaping (Reaching) -> Void,
        onOpened: @escaping (Value) -> Void,
        onRefused: @escaping () -> Void
    ) {
        self.state = state
        self.timer = timer
        self.attempt = attempt
        self.onChange = onChange
        self.onOpened = onOpened
        self.onRefused = onRefused
    }

    public func start() {
        onChange(state)
        bePatient()
        run()
    }

    /// Part of the answer is here, so whoever is asked is not silent: patience begins anew.
    public func progressed() {
        if running != nil, !state.slow, state.failure == nil { bePatient() }
    }

    private func bePatient() {
        cancelPatience?()
        cancelPatience = timer.after(ReconnectTiming.patience) { [weak self] in
            guard let self, state.failure == nil else { return }
            change { $0.slow = true }
        }
    }

    /// Tries now. `restart` also gives up on a try under way, such as one from before the network was back.
    public func again(restart: Bool = false) {
        if running != nil {
            guard restart else { return }
            abandon()
        }
        // An answer that only waits for the viewer is better than another try.
        if pending == nil || state.next != .trying { whenFree { [weak self] in self?.run(isAskedFor: true) } }
    }

    /// While held no new try starts, and a server that answers waits: nothing may move away under a
    /// viewer who is choosing a server or using a download.
    public func hold(_ on: Bool) {
        held = on
        guard !on else { return }
        let action = pending
        pending = nil
        action?()
    }

    public func stop() {
        cancelWait?()
        cancelPatience?()
        abandon()
        pending = nil
    }

    private func change(_ edit: (inout Reaching) -> Void) {
        edit(&state)
        onChange(state)
    }

    private func whenFree(_ action: @escaping () -> Void) {
        if held { pending = action } else { action() }
    }

    private func abandon() {
        running?.cancel()
        running = nil
        current += 1
    }

    private func run(isAskedFor: Bool = false) {
        self.isAskedFor = isAskedFor
        cancelWait?()
        current += 1
        let id = current
        if state.next != .trying { change { $0.next = .trying } }
        running = Task { [weak self, attempt, tries] in
            let outcome = await attempt(tries)
            self?.finish(id, outcome)
        }
    }

    private func finish(_ id: Int, _ outcome: Attempt<Value>) {
        guard id == current else { return }
        running = nil
        switch outcome {
        case let .opened(value):
            whenFree { [weak self] in
                self?.stop()
                self?.onOpened(value)
            }
        case .refused:
            stop()
            onRefused()
        case let .failed(why):
            let delay = ReconnectTiming.delay(after: isAskedFor && tries > 0 ? tries - 1 : tries)
            if !isAskedFor || tries == 0 { tries += 1 }
            change {
                $0.failure = why
                $0.next = .waiting(until: timer.now().addingTimeInterval(delay))
            }
            cancelWait = timer.after(delay) { [weak self] in
                self?.whenFree { self?.run() }
            }
        }
    }
}

extension Reconnect.Timer {
    @MainActor public static var system: Self {
        Self(now: Date.init) { seconds, action in
            let task = Task { @MainActor in
                try? await Task.sleep(for: .seconds(seconds))
                if !Task.isCancelled { action() }
            }
            return { task.cancel() }
        }
    }
}

enum ReconnectTiming {
    /// How long the first try may take before the viewer is told.
    static let patience: TimeInterval = 6

    /// 3 s after the first try, then twice as long each time, up to half a minute.
    static func delay(after tries: Int) -> TimeInterval {
        min(3 * pow(2, Double(min(tries, 10))), 30)
    }

    /// How long a server may take to say who it is: longer each time, for one that is only slow.
    static func identityTimeout(_ tries: Int) -> Duration {
        .seconds(min(4 << min(tries, 10), 20))
    }
}
