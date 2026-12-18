//! Interactive Plex client by default. Rune tooling flags keep snapshots offline
//! unless an explicit loopback emulator was supplied.
use mpx_desktop::{build_app_spec, net::Client, state::DesktopState};

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let mut args: Vec<_> = std::env::args().skip(1).collect();
    let emulator = if let Some(index) = args.iter().position(|a| a == "--emulator") {
        args.remove(index);
        if index == args.len() {
            return Err("--emulator requires a loopback URL".into());
        }
        Some(args.remove(index))
    } else {
        None
    };
    let tooling = args.iter().any(|a| {
        matches!(
            a.as_str(),
            "--snap" | "--tree" | "--scene" | "--help" | "--list-scenes" | "--audit"
        )
    });
    let spec = build_app_spec();
    let client = Client::new(emulator.as_deref())?;
    let mut state = if tooling {
        DesktopState::demo()
    } else {
        DesktopState::interactive(client.clone())
    };
    if tooling && client.is_emulator() {
        let pin = client.pin()?;
        client.approve_local(&pin)?;
        let session = client
            .poll(&pin)?
            .ok_or("Emulator did not approve the PIN")?;
        state.hydrate(
            session.catalog()?,
            mpx_desktop::state::WatchTogetherState::empty(session.device(), &[]),
        );
        state.show_room_panel = false;
    }
    spec.with_state(state).args(args).try_run()?;
    Ok(())
}
