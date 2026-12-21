//! Tear host for a real Multiplex Watch Together room.
//!
//! [`room::RoomHost`] opens three real `mpx_core_rs` peers behind a relay with a
//! total order, and [`watch_together::WatchTogetherTest`] drives SyncPlay commands,
//! lobby presence, staggered leader claims, atomic room swaps and social rings.
//! `--plant-bug` plants `stale-claim-wins`: the relay accepts a second leader claim
//! raced in the same round and overwrites the first creator's prepared room.

mod room;
mod watch_together;

fn main() {
    if let Err(err) = tear_host::serve_tests(vec![Box::new(watch_together::WatchTogetherTest)]) {
        eprintln!("mpx-tear-host: tear channel failed: {err}");
        std::process::exit(1);
    }
}
