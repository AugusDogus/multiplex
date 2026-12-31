#![cfg_attr(not(test), deny(clippy::unwrap_used, clippy::expect_used))]

//! Interactive Plex client by default. Rune tooling flags keep snapshots offline
//! unless an explicit loopback emulator or Plex token was supplied.
use mpx_desktop::{
    artwork::prefetch_artwork,
    build_app_spec,
    headless::{CaptureSubtitle, capture_player},
    net::Client,
    state::{DesktopState, WatchTogetherState},
};

fn option(args: &mut Vec<String>, name: &str) -> Result<Option<String>, String> {
    let Some(index) = args.iter().position(|arg| arg == name) else {
        return Ok(None);
    };
    args.remove(index);
    if args
        .get(index)
        .is_none_or(|v| v.starts_with("--") || v.is_empty())
    {
        return Err(format!("{name} requires a value"));
    }
    Ok(Some(args.remove(index)))
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    #[cfg(all(target_os = "linux", target_env = "gnu"))]
    mpx_desktop::memory::share_heaps();
    let mut args: Vec<_> = std::env::args().skip(1).collect();
    let emulator = option(&mut args, "--emulator")?;
    let room = option(&mut args, "--room-url")?;
    let player = option(&mut args, "--snap-player")?;
    let port =
        option(&mut args, "--mcp-port")?.or_else(|| std::env::var("MPX_DESKTOP_MCP_PORT").ok());
    if let Some(path) = option(&mut args, "--offline")? {
        let state = DesktopState::offline(std::path::Path::new(&path))?;
        build_app_spec().with_state(state).args(args).try_run()?;
        return Ok(());
    }
    let tooling = args.iter().any(|a| {
        matches!(
            a.as_str(),
            "--snap"
                | "--tree"
                | "--scene"
                | "--help"
                | "--list-scenes"
                | "--audit"
                | "--plan"
                | "--html"
                | "--video"
                | "--out"
                | "--trace"
                | "--strip"
        )
    });
    let spec = build_app_spec();
    let client = Client::new(emulator.as_deref())?;
    // Never forward a live account credential to a loopback emulator.
    let token = std::env::var("MPX_PLEX_TOKEN")
        .ok()
        .filter(|t| !client.is_emulator() && !t.trim().is_empty());
    let state = if tooling || player.is_some() {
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
        if let Some(path) = player {
            let key = option(&mut args, "--rating-key")?;
            let ms = match (
                option(&mut args, "--position-ms")?,
                option(&mut args, "--seek-secs")?,
            ) {
                (Some(_), Some(_)) => return Err("Use either --position-ms or --seek-secs.".into()),
                (Some(ms), None) => ms.parse::<u64>()?,
                (None, Some(secs)) => secs
                    .parse::<u64>()?
                    .checked_mul(1000)
                    .ok_or("--seek-secs is too large")?,
                (None, None) => 0,
            };
            let subtitle = match (
                option(&mut args, "--subtitle-text")?,
                option(&mut args, "--select-subtitle")?,
            ) {
                (Some(_), Some(_)) => {
                    return Err("Use either --subtitle-text or --select-subtitle.".into());
                }
                (Some(text), None) => Some(CaptureSubtitle::Text(text)),
                (None, Some(index)) => Some(CaptureSubtitle::Embedded(index.parse::<u32>()?)),
                (None, None) => None,
            };
            let session = session.ok_or("--snap-player requires --emulator or MPX_PLEX_TOKEN")?;
            capture_player(
                &session,
                key.as_deref(),
                ms,
                std::path::Path::new(&path),
                subtitle,
            )?;
            return Ok(());
        }
        if let Some(session) = session {
            let catalog = session.catalog()?;
            prefetch_artwork(&session, &catalog);
            state.hydrate(catalog, WatchTogetherState::empty(session.device(), &[]));
        }
        state
    } else {
        let mut state = DesktopState::interactive_with_token(client.with_credentials()?, token);
        if let Some(url) = room {
            state.join_on_launch(&url)?;
        }
        if let Some(value) = port {
            state.enable_mcp(value.parse::<std::num::NonZeroU16>()?.get())?;
        }
        state
    };
    spec.with_state(state).args(args).try_run()?;
    Ok(())
}
