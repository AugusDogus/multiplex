//! Interactive Plex client by default. Rune tooling flags keep snapshots offline
//! unless an explicit loopback emulator or Plex token was supplied.
use mpx_desktop::{
    artwork::prefetch_artwork,
    build_app_spec,
    net::Client,
    state::{DesktopState, WatchTogetherState},
};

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
    // Never forward a live account credential to a loopback emulator.
    let token = std::env::var("MPX_PLEX_TOKEN")
        .ok()
        .filter(|t| !client.is_emulator() && !t.trim().is_empty());
    let state = if tooling {
        let mut state = DesktopState::demo();
        let session = if let Some(token) = token {
            Some(client.connect_with_token(&token)?)
        } else if client.is_emulator() {
            let pin = client.pin()?;
            client.approve_local(&pin)?;
            Some(
                client
                    .poll(&pin)?
                    .ok_or("Emulator did not approve the PIN")?,
            )
        } else {
            None
        };
        if let Some(session) = session {
            let catalog = session.catalog()?;
            prefetch_artwork(&session, &catalog);
            state.hydrate(catalog, WatchTogetherState::empty(session.device(), &[]));
            state.show_room_panel = false;
        }
        state
    } else {
        DesktopState::interactive_with_token(client, token)
    };
    spec.with_state(state).args(args).try_run()?;
    Ok(())
}
