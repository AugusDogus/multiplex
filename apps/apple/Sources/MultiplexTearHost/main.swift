import Dispatch
import TearHost

// Pump `DispatchQueue.main` on the main thread so `@MainActor` tasks inside
// `MultiplexCore.PlayerTrackSession` and `TrackSwitchCoordinator` execute deterministically on
// Linux, while `serveTests` runs its blocking stdio/channel protocol loop on a worker thread and
// calls `exit(0)` cleanly on EOF.
DispatchQueue.global(qos: .userInitiated).async {
    serveTests([
        AnyTearTest(SyncplayArbiterTest()),
        AnyTearTest(PlayerTrackSessionTest()),
    ])
}

dispatchMain()
