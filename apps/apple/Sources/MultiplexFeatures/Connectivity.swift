#if os(iOS) || os(tvOS)
import Network
import Observation

/// Whether the device has a network at all, for the offline banner.
@MainActor
@Observable
public final class Connectivity {
    public private(set) var isOffline = false
    @ObservationIgnored private let monitor = NWPathMonitor()
    /// Called once each time a network comes back.
    @ObservationIgnored var onReconnect: (@MainActor () -> Void)?

    init() {
        monitor.pathUpdateHandler = { [weak self] path in
            let offline = path.status != .satisfied
            Task { @MainActor in self?.update(offline: offline) }
        }
        monitor.start(queue: .global(qos: .utility))
    }

    deinit { monitor.cancel() }

    private func update(offline: Bool) {
        guard offline != isOffline else { return }
        isOffline = offline
        if !offline { onReconnect?() }
    }
}
#endif
