//! Whether this device has a network at all, for the offline banner.
use std::{
    net::{SocketAddr, UdpSocket},
    sync::{
        Arc, Weak,
        atomic::{AtomicBool, Ordering},
    },
    thread,
    time::Duration,
};

const INTERVAL: Duration = Duration::from_secs(5);
/// Public addresses to ask the system for a route to, one per IP version.
const ROUTES: [(&str, &str); 2] = [
    ("0.0.0.0:0", "1.1.1.1:53"),
    ("[::]:0", "[2606:4700:4700::1111]:53"),
];

/// Connecting a UDP socket picks a route without sending anything, and fails when there is none.
fn has_route() -> bool {
    ROUTES.iter().any(|(local, remote)| {
        remote.parse::<SocketAddr>().is_ok_and(|remote| {
            UdpSocket::bind(local).is_ok_and(|socket| socket.connect(remote).is_ok())
        })
    })
}

/// Watches for the network going away and coming back until the last handle is dropped.
pub(crate) fn watch(wake: rune::Waker) -> Arc<AtomicBool> {
    let offline = Arc::new(AtomicBool::new(false));
    let seen: Weak<AtomicBool> = Arc::downgrade(&offline);
    thread::spawn(move || {
        while let Some(offline) = seen.upgrade() {
            let now = !has_route();
            if offline.swap(now, Ordering::AcqRel) != now {
                wake();
            }
            drop(offline);
            thread::sleep(INTERVAL);
        }
    });
    offline
}
