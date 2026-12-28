import Foundation

/// Signing in on Plex's own page, for iPhone and iPad. A PIN is ready before the button is
/// pressed, so the page opens at once. Plex's page cannot open the app, so polling finds out when
/// the PIN is linked. `saved` keeps the PIN while the page is
/// open: iOS may stop the app meanwhile.
@MainActor
public final class BrowserSignIn {
    /// Where the PIN of a sign-in under way outlives the app. It holds no token.
    public struct SavedPin {
        let load: () -> Pin?
        let save: (Pin?) -> Void

        public init(load: @escaping () -> Pin?, save: @escaping (Pin?) -> Void) {
            self.load = load
            self.save = save
        }

        public static func defaults(_ defaults: UserDefaults, key: String) -> SavedPin {
            SavedPin(
                load: { defaults.data(forKey: key).flatMap { try? JSONDecoder().decode(Pin.self, from: $0) } },
                save: { pin in defaults.set(pin.flatMap { try? JSONEncoder().encode($0) }, forKey: key) }
            )
        }
    }

    public enum Event: Equatable, Sendable {
        /// The press has to wait for a PIN.
        case requesting
        /// Waiting for the sign-in on this page, which `opens` now unless the app was stopped with it open.
        case waiting(page: URL, opens: Bool)
        /// The page was closed before anyone signed in.
        case closed
        case signedIn(token: String)
        case failed(PlexError)
    }

    /// A PIN lives for half an hour; one this young leaves plenty of that to sign in.
    static let freshFor: TimeInterval = 5 * 60
    private static let retryAfter: TimeInterval = 30

    private let ctx: PlexContext
    private let saved: SavedPin
    private let interval: Duration
    private let now: () -> Date
    private let onEvent: (Event) -> Void

    private var prepared: (pin: Pin, at: Date)?
    /// The prepared PIN whose page is open.
    private var opened: (pin: Pin, at: Date)?
    /// The PIN on its way: a press meanwhile waits for that one.
    private var asking: Task<Result<Pin, PlexError>, Never>?
    private var preparing: Task<Void, Never>?
    private var waiting: Task<Void, Never>?
    private var pause: Task<Void, Never>?
    private var checksAgain = false
    private var isClosed = false

    public init(
        _ ctx: PlexContext,
        saved: SavedPin,
        interval: Duration = .seconds(2),
        now: @escaping () -> Date = { Date() },
        onEvent: @escaping (Event) -> Void
    ) {
        self.ctx = ctx
        self.saved = saved
        self.interval = interval
        self.now = now
        self.onEvent = onEvent
    }

    /// Has a PIN ready while the sign-in button shows, and replaces it before it grows old.
    public func prepare() {
        guard preparing == nil else { return }
        preparing = Task {
            while !Task.isCancelled {
                // The button asks again and says what is wrong if this fails.
                _ = await freshPin()
                let age = prepared.map { now().timeIntervalSince($0.at) }
                try? await Task.sleep(for: .seconds(age.map { max(0, Self.freshFor - $0) } ?? Self.retryAfter))
            }
        }
    }

    public func start() {
        stopWaiting()
        if let pin = freshPrepared { return open(pin) }
        onEvent(.requesting)
        waiting = Task {
            let asked = await freshPin()
            guard !Task.isCancelled else { return }
            switch asked {
            case let .success(pin): open(pin)
            case let .failure(error): onEvent(.failed(error))
            }
        }
    }

    /// Goes on with a sign-in whose page was open when the app was stopped. False if there is none.
    public func resume() -> Bool {
        guard let pin = saved.load() else { return false }
        guard pin.status(at: now()) != .expired, let page = PlexAuth.signInPage(ctx, pin) else {
            saved.save(nil)
            return false
        }
        wait(pin, page: page, opens: false)
        return true
    }

    /// The person is back: asks Plex now. Nothing happens unless a sign-in is under way.
    public func check() {
        guard saved.load() != nil, waiting != nil else { return }
        checksAgain = true
        pause?.cancel()
    }

    /// The person closed the page. They may have signed in first, so Plex has the last word.
    public func pageClosed() {
        guard saved.load() != nil, waiting != nil else { return }
        isClosed = true
        check()
    }

    /// Forgets the sign-in under way and its PIN; an unlinked one just expires.
    public func stop() {
        stopWaiting()
        stopPreparing()
        saved.save(nil)
    }

    private func stopWaiting() {
        waiting?.cancel()
        waiting = nil
        pause?.cancel()
        isClosed = false
    }

    private func stopPreparing() {
        preparing?.cancel()
        preparing = nil
    }

    private var freshPrepared: Pin? {
        prepared.flatMap { now().timeIntervalSince($0.at) < Self.freshFor ? $0.pin : nil }
    }

    private func freshPin() async -> Result<Pin, PlexError> {
        if let pin = freshPrepared { return .success(pin) }
        if let asking { return await asking.value }
        let asking = Task { () -> Result<Pin, PlexError> in
            do throws(PlexError) {
                let pin = try await PlexAuth.createStrongPin(ctx)
                prepared = (pin, now())
                return .success(pin)
            } catch {
                return .failure(error)
            }
        }
        self.asking = asking
        let answer = await asking.value
        self.asking = nil
        return answer
    }

    private func open(_ pin: Pin) {
        guard let page = PlexAuth.signInPage(ctx, pin) else { return }
        stopPreparing()
        opened = prepared
        prepared = nil
        saved.save(pin)
        wait(pin, page: page, opens: true)
    }

    private func wait(_ pin: Pin, page: URL, opens: Bool) {
        isClosed = false
        waiting = Task {
            while !Task.isCancelled {
                checksAgain = false
                let wasClosed = isClosed
                let event = await ask(about: pin, wasClosed: wasClosed)
                guard !Task.isCancelled else { return }
                if let event { return end(event) }
                if !checksAgain { await rest() }
            }
        }
        onEvent(.waiting(page: page, opens: opens))
    }

    private func rest() async {
        let pause = Task { _ = try? await Task.sleep(for: interval) }
        self.pause = pause
        await pause.value
    }

    private func end(_ event: Event) {
        waiting = nil
        // The same page opens at once if they change their mind.
        if event == .closed { prepared = opened }
        opened = nil
        onEvent(event)
        saved.save(nil)
    }

    /// What one check settles, or `nil` to go on waiting. A check that fails for now says nothing
    /// about the PIN: going to another app for a code suspends this one with a request in flight.
    private func ask(about pin: Pin, wasClosed: Bool) async -> Event? {
        do throws(PlexError) {
            switch try await PlexAuth.checkStrongPin(ctx, pin).status(at: now()) {
            case let .claimed(token): return .signedIn(token: token)
            case .expired: return .failed(.signInExpired)
            case .pending: return wasClosed ? .closed : nil
            }
        } catch {
            // Plex forgets a PIN once it expires.
            if case .httpStatus(_, _, 404) = error { return .failed(.signInExpired) }
            guard error.isTransient else { return .failed(error) }
            return pin.status(at: now()) == .expired ? .failed(.signInExpired) : nil
        }
    }
}
