mod support;

use mpx_core_rs::{Authority, SyncplayAction, SyncplayOutcome};
use mpx_desktop::{
    net::{Client, Error, Room, Session},
    syncplay_ws::Syncplay,
};
use mpx_protocol::DriftConfig;
use serde_json::{Value, json};
use std::{
    io::Read,
    net::{TcpListener, TcpStream},
    thread,
    time::{Duration, Instant},
};
use tungstenite::{Message, WebSocket};

type TestResult<T = ()> = Result<T, Box<dyn std::error::Error + Send + Sync>>;
type Peer = WebSocket<TcpStream>;
const TIMEOUT: Duration = Duration::from_secs(3);

fn fixture() -> TestResult<(TcpListener, Session)> {
    // Reuse the scripted account and discovery routes, then take over the same
    // loopback origin for the fault-injecting WebSocket peer.
    let listener = TcpListener::bind("127.0.0.1:0")?;
    let http = listener.try_clone()?;
    let server = thread::spawn(move || support::serve(http));
    let client = Client::new(Some(&format!("http://{}", listener.local_addr()?)))?;
    let session = client.connect_with_token("account")?;
    session.leave("room-1")?;
    server.join().map_err(|_| "HTTP peer panicked")??;
    Ok((listener, session))
}

fn read(peer: &mut Peer) -> TestResult<Value> {
    Ok(serde_json::from_str(peer.read()?.to_text()?)?)
}

fn state(peer: &mut Peer, position: f64, paused: bool) -> TestResult {
    let frame = json!({"State":{"commandId":7,"playstate":{"position":position,"paused":paused}}});
    peer.send(Message::text(frame.to_string()))?;
    Ok(())
}

fn connect(listener: &TcpListener, session: &Session) -> TestResult<(Syncplay, Peer)> {
    let room = Room {
        id: "room-1".into(),
        title: "Fault test".into(),
        source_uri: String::new(),
        users: vec![],
        syncplay_host: None,
        syncplay_port: None,
        created_by: None,
        starts_at: None,
    };
    let (mut client, mut peer) = thread::scope(|scope| -> TestResult<_> {
        let client = scope.spawn(|| Syncplay::connect(session, room));
        let (tcp, _) = listener.accept()?;
        tcp.set_read_timeout(Some(TIMEOUT))?;
        tcp.set_nodelay(true)?;
        let peer = tungstenite::accept(tcp)?;
        Ok((client.join().map_err(|_| "client panicked")??, peer))
    })?;
    let hello = read(&mut peer)?;
    assert_eq!(hello["Hello"]["room"]["name"], "room-1");
    peer.send(Message::text(hello.to_string()))?;
    client.poll()?;
    assert!(read(&mut peer)?["List"].is_object());
    let ping = read(&mut peer)?;
    assert!(ping["Ping"].is_number());
    peer.send(Message::text(json!({"Pong":ping["Ping"]}).to_string()))?;
    state(&mut peer, 12.5, true)?;
    let start = Instant::now();
    while client.poll()?.is_none() {
        assert!(start.elapsed() < TIMEOUT, "missing initial state");
    }
    Ok((client, peer))
}

fn disconnected(client: &mut Syncplay) {
    let start = Instant::now();
    loop {
        match client.poll() {
            Err(Error::Socket) => return,
            Ok(None) => assert!(start.elapsed() < TIMEOUT, "socket stayed open"),
            result => panic!("unexpected poll result {result:?}"),
        }
    }
}

#[test]
fn close_rolls_back_multiple_outstanding_controls() -> TestResult {
    let (listener, session) = fixture()?;
    let (mut client, mut peer) = connect(&listener, &session)?;
    let confirmed = client.state.syncplay.clone();
    client.control(23_000, Some(false))?;
    client.control(42_000, None)?;
    assert_eq!(read(&mut peer)?["State"]["commandId"], 8);
    assert_eq!(read(&mut peer)?["State"]["commandId"], 9);
    assert_eq!(client.state.syncplay.authority(), Authority::Claimed);
    peer.close(None)?;
    disconnected(&mut client);
    assert_eq!(client.state.syncplay, confirmed);
    Ok(())
}

#[test]
fn self_echo_clears_the_probe_and_confirms_the_seek_before_disconnect() -> TestResult {
    let (listener, session) = fixture()?;
    let (client, mut peer) = connect(&listener, &session)?;
    let mut client = client.with_liveness(1, 1);
    client.control(19_000, None)?;
    let mut echo = read(&mut peer)?;
    echo["State"]["playstate"]["setBy"] = json!(client.state.syncplay.local_device_id());
    client.poll()?;
    // Reply with a State before reading the probe, so no automatic Pong is sent.
    peer.send(Message::text(echo.to_string()))?;
    assert!(client.poll()?.is_none());
    assert_eq!(client.state.syncplay.authority(), Authority::Confirmed);
    client.poll()?;
    assert!(matches!(peer.read()?, Message::Ping(_)));
    assert!(matches!(peer.read()?, Message::Ping(_)));
    drop(peer);
    disconnected(&mut client);
    assert_eq!(client.state.syncplay.snapshot().command_id, 8);
    assert_eq!(client.state.syncplay.snapshot().position_ms, 19_000);
    Ok(())
}

#[test]
fn silent_blackhole_probes_once_and_reconnects_at_the_confirmed_revision() -> TestResult {
    let (listener, session) = fixture()?;
    let (client, mut peer) = connect(&listener, &session)?;
    let start = Instant::now();
    let mut client = client.with_liveness(1, 100);
    let confirmed = client.state.syncplay.clone();
    assert_eq!(client.control(42_000, None)?.command_id, 8);
    let seek = read(&mut peer)?;
    assert_eq!(seek["State"]["playstate"]["doSeek"], true);
    assert_eq!(seek["State"]["playstate"]["position"], 42.0);

    // No server writes, close, or reset. Tungstenite queues a Pong on read,
    // so leave it unflushed and inspect the underlying TCP stream for EOF.
    client.poll()?;
    assert!(matches!(peer.read()?, Message::Ping(_)));
    disconnected(&mut client);
    assert!(start.elapsed() >= Duration::from_millis(101));
    assert_eq!(peer.get_mut().read(&mut [0])?, 0);
    assert_eq!(client.state.syncplay, confirmed);
    assert!(matches!(client.control(80_000, None), Err(Error::Socket)));
    assert_eq!(client.state.syncplay, confirmed);

    let (reconnected, _peer) = connect(&listener, &session)?;
    let replay = reconnected.state.syncplay.snapshot();
    assert_eq!(replay.command_id, 7);
    assert_eq!(replay.position_ms, 12_500);
    assert_eq!(reconnected.state.syncplay.authority(), Authority::Confirmed);
    Ok(())
}

fn tick(
    client: &mut Syncplay,
    peer: &mut Peer,
    seconds: f64,
    local_ms: u64,
) -> TestResult<SyncplayOutcome> {
    state(peer, seconds, false)?;
    let start = Instant::now();
    loop {
        if let Some(outcome) = client.poll_with_position(|| Some(local_ms))? {
            return Ok(outcome);
        }
        assert!(start.elapsed() < TIMEOUT, "missing room tick");
    }
}

#[test]
fn mid_segment_hls_rebuffer_nudges_then_seeks_and_converges() -> TestResult {
    let (listener, session) = fixture()?;
    let (mut client, mut peer) = connect(&listener, &session)?;
    let config = DriftConfig::default();
    tick(&mut client, &mut peer, 13.0, 13_000)?;

    // The decoder stalls midway through a segment. The room keeps advancing.
    let stalled = 13_500;
    let moderate = tick(&mut client, &mut peer, 13.7, stalled)?;
    let SyncplayAction::SoftNudge {
        playback_rate,
        drift_ms,
    } = moderate.action
    else {
        return Err("expected a rate nudge during short rebuffer".into());
    };
    assert_eq!(drift_ms, 200);
    assert!(playback_rate > 1.0 && playback_rate <= config.max_rate);
    assert_eq!(client.state.last_drift_ms, drift_ms);

    let large = tick(&mut client, &mut peer, 15.0, stalled)?;
    assert_eq!(
        large.action,
        SyncplayAction::HardSeek {
            target_position_ms: 15_000,
            paused: false
        }
    );
    assert_eq!(client.state.last_drift_ms, 1_500);
    let resumed = tick(&mut client, &mut peer, 15.5, large.position_ms + 500)?;
    assert_eq!(resumed.action, SyncplayAction::None);
    assert_eq!(resumed.playback_rate, 1.0);
    assert_eq!(client.state.last_drift_ms, 0);
    Ok(())
}

#[test]
fn unreadable_frames_and_other_versions_leave_the_room_in_sync() -> TestResult {
    let (listener, session) = fixture()?;
    let (mut client, mut peer) = connect(&listener, &session)?;
    for frame in [json!({"Chat":{}}), json!({"Error":{"message":"no"}})] {
        peer.send(Message::text(frame.to_string()))?;
        assert!(matches!(client.poll(), Err(Error::Frame)));
    }
    // Web and Android do not compare versions either.
    let hello = json!({"Hello":{"version":"1.7.0","username":"me","room":{"name":"room-1"}}});
    peer.send(Message::text(hello.to_string()))?;
    client.poll()?;
    assert!(read(&mut peer)?["List"].is_object());
    assert_eq!(
        tick(&mut client, &mut peer, 13.0, 13_000)?.position_ms,
        13_000
    );
    Ok(())
}
