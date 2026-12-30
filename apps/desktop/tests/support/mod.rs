//! A scripted Plex peer, independent of the client codecs. A short script keeps
//! the workspace suite offline without needing Bun, mpv or a fixed port.
use serde_json::{Value, json};
use std::{
    io::{BufRead, BufReader, Read, Write},
    net::{TcpListener, TcpStream},
    time::Duration,
};
use tungstenite::{Message, WebSocket};
type Result<T = ()> = std::result::Result<T, Box<dyn std::error::Error + Send + Sync>>;
type Peer = WebSocket<TcpStream>;

fn read(peer: &mut Peer) -> Result<Value> {
    Ok(serde_json::from_str(peer.read()?.to_text()?)?)
}
fn send(peer: &mut Peer, value: Value) -> Result {
    peer.send(Message::text(value.to_string()))?;
    Ok(())
}
fn relay(a: &mut Peer, b: &mut Peer) -> Result {
    let mut seats = serde_json::Map::new();
    let mut host_name = None;
    for peer in [&mut *a, &mut *b] {
        let hello = read(peer)?;
        assert_eq!(hello["Hello"]["version"], "1.6.4");
        assert_eq!(hello["Hello"]["room"]["name"], "room-1");
        let name = hello["Hello"]["username"].as_str().ok_or("username")?;
        host_name.get_or_insert_with(|| name.to_owned());
        seats.insert(name.into(), json!({"isReady":true}));
        send(peer, hello)?;
    }
    for peer in [&mut *a, &mut *b] {
        assert!(read(peer)?["List"].is_object());
        let file = read(peer)?;
        let name: Value =
            serde_json::from_str(file["Set"]["file"]["name"].as_str().ok_or("file")?)?;
        assert_eq!(
            name["uri"],
            "server://multiplex-local-pms/com.plexapp.plugins.library/library/metadata/101"
        );
        let ping = read(peer)?;
        assert!(ping["Ping"].is_number());
        assert_eq!(read(peer)?["Set"]["ready"]["isReady"], true);
        send(peer, json!({"List":{"room-1":seats}}))?;
        send(peer, json!({"Ping":42}))?;
        send(peer, json!({"Pong":ping["Ping"]}))?;
    }
    for peer in [&mut *a, &mut *b] {
        assert_eq!(read(peer)?["Pong"], 42)
    }
    let state = read(a)?;
    assert_eq!(state["State"]["playstate"]["position"], 43.25);
    assert_eq!(state["State"]["playstate"]["doSeek"], true);
    send(
        a,
        json!({"State":{
            "playstate":{"paused":true,"position":43.25,"setBy":host_name},
            "ignoringOnTheFly":{"client":1,"server":7}
        }}),
    )?;
    send(b, state)?;
    let reply = read(a)?;
    assert_eq!(
        reply["State"]["ignoringOnTheFly"],
        json!({"client":0,"server":7})
    );
    assert_eq!(reply["State"]["playstate"]["doSeek"], false);
    Ok(())
}

fn playable(id: &str, kind: &str, title: &str, path: &str) -> Value {
    json!({"MediaContainer":{"Metadata":[{"ratingKey":id,"type":kind,"title":title,"duration":120000,
        "Media":[{"container":"mp3","Part":[{"key":path}]}]}]}})
}

/// Scripts the reply to the next `PUT /library/parts/42`. Unscripted PUTs succeed.
#[allow(dead_code, reason = "only the worker unit tests script PMS faults")]
pub enum PutReply {
    /// PMS applies the selection and replies 200.
    Apply,
    /// PMS applies the selection, then the connection drops before any response.
    Drop,
    /// PMS refuses the selection with this HTTP status.
    Refuse(u16),
}

pub fn serve(listener: TcpListener) -> Result {
    serve_with_download(listener, None)
}
pub fn serve_with_download(
    listener: TcpListener,
    clip: Option<(Vec<u8>, std::sync::mpsc::Sender<String>)>,
) -> Result {
    serve_with_requests(listener, clip, None, None)
}
pub fn serve_with_requests(
    listener: TcpListener,
    clip: Option<(Vec<u8>, std::sync::mpsc::Sender<String>)>,
    requests: Option<std::sync::mpsc::Sender<String>>,
    puts: Option<std::sync::mpsc::Receiver<PutReply>>,
) -> Result {
    serve_catalog(listener, clip, requests, puts, false)
}

pub fn serve_catalog(
    listener: TcpListener,
    clip: Option<(Vec<u8>, std::sync::mpsc::Sender<String>)>,
    requests: Option<std::sync::mpsc::Sender<String>>,
    puts: Option<std::sync::mpsc::Receiver<PutReply>>,
    extended_library: bool,
) -> Result {
    serve_all(listener, clip, requests, puts, None, extended_library)
}

/// With `reports`, sends every timeline report and watched mark there.
pub fn serve_all(
    listener: TcpListener,
    clip: Option<(Vec<u8>, std::sync::mpsc::Sender<String>)>,
    requests: Option<std::sync::mpsc::Sender<String>>,
    puts: Option<std::sync::mpsc::Receiver<PutReply>>,
    reports: Option<std::sync::mpsc::Sender<String>>,
    extended_library: bool,
) -> Result {
    let mut logins = 0;
    let addr = listener.local_addr()?;
    let mut current = 0;
    let mut approved = false;
    let mut movie_pages = 0;
    let source = |key: &str, kind: &str, title: &str| {
        json!({
            "key":format!("/library/sections/{key}/all"), "sourceType":kind,
            "machineIdentifier":"multiplex-local-pms", "providerIdentifier":"com.plexapp.plugins.library",
            "directoryID":key, "title":title, "serverFriendlyName":"Local", "isFullOwnedServer":true,
            "unknownSourceField": [42]
        })
    };
    let pins = if extended_library {
        let mut other = source("10", "movie", "Other server");
        other["machineIdentifier"] = json!("remote");
        let mut provider = source("10", "movie", "Other provider");
        provider["providerIdentifier"] = json!("other");
        vec![
            source("4", "show", "Anime"),
            other,
            provider,
            source("2", "show", "TV Shows"),
            source("88", "movie", "Deleted"),
        ]
    } else {
        vec![
            source("1", "movie", "Movies"),
            source("2", "show", "TV Shows"),
        ]
    };
    let mut experience = json!({
        "recentSearches":["Orbit"], "homeSettings":{"nested":[1,2]},
        "sidebarSettings":{"hasCompletedSetup":false, "extra":"preserve", "pinnedSources":pins}
    });
    let mut sessions = std::collections::HashSet::new();

    let mut offset = 0_u64;
    let mut grids = 0;
    let mut selections = Vec::new();
    let mut stopped = std::collections::HashSet::new();
    let mut host = None;
    let mut guest = None;
    let room = json!({"id":"room-1","sourceUri":"server://multiplex-local-pms/com.plexapp.plugins.library/library/metadata/101","title":"Desktop test",
        "users":[{"id":1,"title":"Viewer 1"},{"id":2,"title":"Viewer 2"}]});
    for stream in listener.incoming() {
        let mut stream = stream?;
        stream.set_read_timeout(Some(Duration::from_secs(6)))?;
        let mut prefix = [0; 8];
        let n = stream.peek(&mut prefix)?;
        if prefix[..n].starts_with(b"GET /ws") {
            let mut peer = tungstenite::accept(stream)?;
            if let Some(a) = host.as_mut() {
                relay(a, &mut peer)?;
                guest = Some(peer);
            } else {
                host = Some(peer);
            }
            continue;
        }
        let mut reader = BufReader::new(&stream);
        let mut line = String::new();
        // A player that was closed at once can hang up before it asks for anything.
        if reader.read_line(&mut line)? == 0 {
            continue;
        }
        let mut words = line.split_whitespace();
        let method = words.next().ok_or("method")?;
        let target = words.next().ok_or("path")?;
        let (path, query) = target.split_once('?').unwrap_or((target, ""));
        let mut headers = String::new();
        while reader.read_line(&mut headers)? > 0 && !headers.ends_with("\r\n\r\n") {}
        // GStreamer asks for the stream itself, without Plex headers.
        let transcode = path == "/video/:/transcode/universal/start.m3u8";
        if path == "/movie.m3u8" || transcode {
            if let Some(tx) = requests.as_ref().filter(|_| transcode) {
                tx.send(target.to_owned())?;
            }
            let _ = stream.write_all(
                b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
            );
            continue;
        }
        let headers = headers.to_ascii_lowercase();
        let header = |key: &str| {
            headers
                .lines()
                .find_map(|line| line.strip_prefix(key))
                .map(str::trim)
        };
        let mut body = vec![0; header("content-length:").unwrap_or("0").parse()?];
        reader.read_exact(&mut body)?;
        assert!(header("x-plex-client-identifier:").is_some());
        if path == "/library/sections/watchlist/all" {
            assert_eq!(header("x-plex-token:"), Some("account"));
        } else if path.starts_with("/library/")
            || path == "/playlists"
            || path.starts_with("/hubs/")
            || path.starts_with("/:/")
            || path.starts_with("/livetv/")
            || path == "/photo/:/transcode"
        {
            assert!(header("x-plex-token:") == Some("pms"));
        } else if path.starts_with("/rooms")
            || path.starts_with("/api/v2/user")
            || path == "/api/v2/resources"
        {
            assert!(header("x-plex-token:") == Some("account"));
        }
        if path.starts_with("/api/v2/user") && !query.is_empty() {
            assert_eq!(header("x-plex-product:"), Some("plex web"));
            assert_eq!(header("accept:"), Some("application/json"));
        }
        let value = match (method, path) {
            ("GET", "/library/sections/watchlist/all") if extended_library => {
                let start = match query {
                    "X-Plex-Container-Start=0&X-Plex-Container-Size=50" => 0,
                    "X-Plex-Container-Start=50&X-Plex-Container-Size=50" => 50,
                    _ => return Err(format!("unexpected watchlist page {query}").into()),
                };
                let items: Vec<_> = (start..(start + 50).min(53))
                    .map(|i| json!({"ratingKey":i.to_string(),"title":format!("Film {i}"),"type":"movie"}))
                    .collect();
                json!({"MediaContainer":{
                    "size":items.len(),"totalSize":53,"offset":start,"Metadata":items
                }})
            }
            ("GET", "/library/sections/watchlist/all") => {
                assert_eq!(query, "X-Plex-Container-Start=0&X-Plex-Container-Size=50");
                // Discover may be down even while the local server works.
                write!(
                    stream,
                    "HTTP/1.1 503 Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                )?;
                continue;
            }
            ("GET", "/api/v2/user") if !query.is_empty() => {
                assert_eq!(
                    query,
                    "includeSubscriptions=1&includeProviders=1&includeSettings=1&includeSharedSettings=1"
                );
                json!({"settings":[{"id":"other","type":"json","value":"{}"},
                    {"id":"experience","type":"json","value":experience.to_string()}]})
            }
            ("GET", "/api/v2/home/users") => json!({"users":[]}),
            // Read for the pictures of the people in a room. Nobody here has one.
            ("POST", "/community/api") => json!({"data":{"allFriendsV2":[]}}),
            ("GET", "/api/users") => {
                let body = "<MediaContainer/>";
                write!(
                    stream,
                    "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nContent-Type: application/xml\r\nConnection: close\r\n\r\n{body}",
                    body.len()
                )?;
                continue;
            }
            ("POST", "/api/v2/user/settings") => {
                assert_eq!(query, "sharedSettings=1");
                assert_eq!(header("content-type:"), Some("application/json"));
                let session = header("x-plex-session-identifier:").ok_or("missing session")?;
                assert!(sessions.insert(uuid::Uuid::parse_str(session)?));
                let envelope: Value = serde_json::from_slice(&body)?;
                let settings: Value =
                    serde_json::from_str(envelope["value"].as_str().ok_or("settings")?)?;
                let next: Value =
                    serde_json::from_str(settings[0]["value"].as_str().ok_or("experience")?)?;
                assert_eq!(
                    envelope,
                    json!({"value":json!([{"id":"experience","type":"json","value":next.to_string(),"hidden":true}]).to_string()})
                );
                let mut expected = experience.clone();
                expected["sidebarSettings"]["pinnedSources"] =
                    next["sidebarSettings"]["pinnedSources"].clone();
                assert_eq!(next, expected);
                let next_pins = &next["sidebarSettings"]["pinnedSources"];
                if next_pins[5]["directoryID"] == "12" {
                    write!(
                        stream,
                        "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                    )?;
                    continue;
                }
                assert_eq!(&next_pins.as_array().ok_or("pins")?[..pins.len()], pins);
                if let Some(pin) = next_pins.get(pins.len()) {
                    assert_eq!(
                        pin,
                        &json!({"key":"source--movies--multiplex-local-pms--com.plexapp.plugins.library--10","sourceType":"movies",
                        "machineIdentifier":"multiplex-local-pms","providerIdentifier":"com.plexapp.plugins.library",
                        "directoryID":"10","title":"Cinema","serverFriendlyName":"Local","isFullOwnedServer":true})
                    );
                }
                experience = next;
                json!({})
            }
            ("POST", "/api/v2/pins") => {
                current += 1;
                approved = false;
                json!({"code":"ABCD","id":current})
            }
            ("POST", p) if p == format!("/emulate/pins/{current}/approve") => {
                approved = true;
                json!({})
            }
            ("GET", p) if p == format!("/api/v2/pins/{current}") => {
                json!({"code":"ABCD","id":current,"authToken":approved.then_some("account")})
            }
            ("GET", "/api/v2/user") => {
                if clip.is_some() {
                    movie_pages = 0;
                    logins += 1;
                    if logins == 2 {
                        write!(
                            stream,
                            "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                        )?;
                        continue;
                    }
                }
                json!({"id":current,"uuid":"profile-1","title":format!("Viewer {current}")})
            }
            ("GET", "/library/streams/10.srt") => {
                write!(
                    stream,
                    "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                )?;
                continue;
            }
            ("GET", "/library/parts/42/video.mp4") => {
                let (data, _) = clip.as_ref().ok_or("unexpected download")?;
                write!(
                    stream,
                    "HTTP/1.1 200 OK\r\nContent-Type: video/mp4\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                    data.len()
                )?;
                stream.write_all(data)?;
                continue;
            }
            ("GET", "/api/v2/resources") => {
                let resource = |id: &str| {
                    json!({"name":"Local","provides":"server","clientIdentifier":id,"accessToken":"pms",
                "connections":[{"uri":format!("http://{addr}"),"protocol":"http","address":"127.0.0.1","port":addr.port(),"local":true,"relay":false}]})
                };
                let mut shared = resource("multiplex-local-pms");
                shared["name"] = json!("Shared");
                let mut stale = resource("stale-pms");
                stale["owned"] = json!(true);
                let mut local = resource("multiplex-local-pms");
                local["owned"] = json!(true);
                json!([shared, stale, local])
            }
            ("GET", "/identity") => {
                assert!(header("x-plex-token:").is_none());
                json!({"MediaContainer":{"machineIdentifier":"multiplex-local-pms"}})
            }
            ("GET", "/hubs/sections/10") if extended_library => {
                let item = json!({"ratingKey":"201","type":"show","title":"Orbit"});
                json!({"MediaContainer":{"Hub":[
                    {"Metadata":[item]}, {"title":"  ","Metadata":[item]}, {"title":"Empty"},
                    {"title":"New","Metadata":[item]}
                ]}})
            }
            ("GET", path) if path.starts_with("/hubs/sections/") => {
                assert_eq!(query, "count=12");
                json!({"MediaContainer":{"Hub":[]}})
            }
            ("GET", "/playlists") if extended_library => {
                assert!(query.is_empty());
                json!({"MediaContainer":{"Metadata":[
                    {"ratingKey":"31","playlistType":"audio","title":"Songs"},
                    {"playlistType":"unknown"},
                    {"ratingKey":"32","playlistType":"photo","title":"Photos"},
                    {"ratingKey":"33","playlistType":"video","title":"Films"}
                ]}})
            }
            ("GET", path) if path.ends_with("/collections") || path == "/playlists" => {
                json!({"MediaContainer":{"size":0}})
            }
            ("GET", "/hubs/continueWatching") => {
                if offset == 0 {
                    json!({"MediaContainer":{"Metadata":[]}})
                } else {
                    let mut page = playable("101", "movie", "First Light", "/movie.m3u8");
                    let items = page["MediaContainer"]["Metadata"]
                        .as_array_mut()
                        .ok_or("metadata")?;
                    items[0]["viewOffset"] = json!(offset);
                    items[0]["thumb"] = json!("/thumb/0");
                    items[0]["art"] = json!("/art/0");
                    items.push(json!({
                        "ratingKey":"203","type":"episode","title":"Orbit",
                        "summary":"The crew reaches orbit.","grandparentTitle":"Launch","grandparentRatingKey":"show-120",
                        "index":2,"parentIndex":1,"thumb":"/still/2","grandparentThumb":"/poster",
                        "grandparentArt":"/art/0","Media":[{"Part":[{"key":"/tv.m3u8"}]}]
                    }));
                    page
                }
            }
            ("PUT", "/library/parts/42") => {
                if let Some(tx) = &requests {
                    tx.send(target.to_owned())?;
                }
                match puts.as_ref().and_then(|rx| rx.try_recv().ok()) {
                    Some(PutReply::Refuse(status)) => {
                        write!(
                            stream,
                            "HTTP/1.1 {status} Refused\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                        )?;
                        continue;
                    }
                    Some(PutReply::Drop) => {
                        selections.push(query.to_owned());
                        continue;
                    }
                    Some(PutReply::Apply) | None => {
                        selections.push(query.to_owned());
                        json!({})
                    }
                }
            }
            ("GET", "/video/:/transcode/universal/decision") => {
                assert_eq!(header("x-plex-token:"), Some("pms"));
                let params: std::collections::HashMap<_, _> =
                    url::form_urlencoded::parse(query.as_bytes()).collect();
                assert_eq!(params.get("hasMDE").map(AsRef::as_ref), Some("1"));
                assert_eq!(
                    params.get("X-Plex-Platform").map(AsRef::as_ref),
                    Some("Web")
                );
                // A real server judges the header too, and refuses "linux".
                assert_eq!(header("x-plex-platform:"), Some("web"));
                json!({"MediaContainer":{"generalDecisionCode":1001,"transcodeDecisionCode":1001}})
            }
            ("GET", "/video/:/transcode/universal/stop") => {
                assert_eq!(header("x-plex-token:"), Some("pms"));
                let id = uuid::Uuid::parse_str(query.strip_prefix("session=").ok_or("session")?)?;
                assert!(stopped.insert(id));
                if let Some(tx) = &requests {
                    tx.send(target.to_owned())?;
                }
                json!({})
            }
            ("GET", "/:/timeline") if query.contains("%2Flivetv%2Fsessions%2F") => {
                if let Some(tx) = &requests {
                    tx.send(target.to_owned())?;
                }
                json!({})
            }
            ("GET", "/:/timeline") => {
                let query: std::collections::HashMap<_, _> =
                    url::form_urlencoded::parse(query.as_bytes()).collect();
                assert_eq!(query["ratingKey"], "101");
                if let Some((_, tx)) = &clip {
                    assert_eq!(query["state"], "stopped");
                    assert_eq!(query["duration"], "60000");
                    tx.send(query["time"].to_string())?;
                } else if let Some(tx) = &reports {
                    tx.send(target.to_owned())?;
                } else if requests.is_none() {
                    // Worker tests that watch requests stop playback at any position.
                    if !selections.is_empty() {
                        assert_eq!(query["state"], "stopped");
                        assert_eq!(query["time"], "25000");
                    } else {
                        assert_eq!(query["state"], "paused");
                        assert_eq!(query["duration"], "120000");
                    }
                }
                offset = query["time"].parse()?;
                json!({})
            }
            ("GET", "/:/scrobble" | "/:/unscrobble") => {
                assert_eq!(query, "key=101&identifier=com.plexapp.plugins.library");
                if let Some((_, tx)) = &clip {
                    tx.send(path.to_string())?;
                } else if let Some(tx) = &reports {
                    tx.send(target.to_owned())?;
                }
                offset = 0;
                json!({})
            }
            // Watchlist titles this server has: none.
            ("GET", path)
                if path.starts_with("/library/sections/") && query.starts_with("guid=") =>
            {
                json!({"MediaContainer":{"size":0}})
            }
            // What a library holds and how it sorts, asked for before its grid.
            ("GET", path)
                if path.starts_with("/library/sections/") && query.starts_with("includeMeta=1") =>
            {
                json!({"MediaContainer":{"Meta":{"Type":[
                    {"key":format!("{path}?type=2"),"type":"show","title":"TV Shows","active":true,
                     "Sort":[{"key":"titleSort","title":"Title","defaultDirection":"asc","active":true,"activeDirection":"asc"}]}
                ]}}})
            }
            ("GET", path) if path.ends_with("/categories") => json!({"MediaContainer":{"size":0}}),
            ("GET", "/hubs") => json!({"MediaContainer":{"Hub":[{
                "hubIdentifier":"home.movies.recent","type":"movie","title":"Recently Added Movies",
                "key":"/hubs/home/recentlyAdded?type=1","size":1,"more":true,
                "Metadata":[{"ratingKey":"101","type":"movie","title":"First Light","thumb":"/thumb/0","art":"/art/0"}]
            }]}}),
            ("GET", "/hubs/search") => {
                assert_eq!(query, "query=Time+%26+Space&limit=20&includeCollections=1");
                json!({"MediaContainer":{"Hub":[{"Metadata":[{"type":"show","ratingKey":"201","title":"Time & Space"}]},{"type":"collection","Metadata":[{"type":"collection","ratingKey":"901","key":"/library/collections/901/children","title":"Time & Space","childCount":"2"}]}]}})
            }
            ("GET", "/library/metadata/201/children") => json!({"MediaContainer":{"Metadata":[
                {"type":"season","ratingKey":"202","title":"Season 1"},
                {"type":"season","ratingKey":"205","title":"Season 2"}
            ]}}),
            ("GET", "/library/metadata/205/children") => {
                playable("206", "episode", "Pilot", "/pilot.mp4")
            }
            // The room's own title, looked up for its Home poster when no shelf has loaded it.
            ("GET", "/library/metadata/101") => {
                let part = if clip.is_some() {
                    "/library/parts/42/video.mp4"
                } else {
                    "/movie"
                };
                let mut page = playable("101", "movie", "Desktop movie", part);
                if offset > 0 {
                    page["MediaContainer"]["Metadata"][0]["viewOffset"] = json!(offset);
                }
                page
            }
            ("GET", "/library/metadata/206") => {
                assert_eq!(query, "includeMarkers=1");
                let mut page = playable("206", "episode", "Pilot", "/pilot.mp4");
                let item = &mut page["MediaContainer"]["Metadata"][0];
                item["Marker"] = json!([{"type":"intro","startTimeOffset":5000,"endTimeOffset":45000},{"type":"credits","startTimeOffset":100000,"endTimeOffset":120000}]);
                item["Media"][0]["Part"][0]["Stream"] = json!([{"id":1,"streamType":1,"codec":"h264"},{"id":2,"streamType":2,"language":"English"},{"id":3,"streamType":3,"displayTitle":"German SDH"}]);
                page
            }
            ("GET", "/library/sections") if extended_library => {
                json!({"MediaContainer":{"Directory":[{"key":"10","type":"movie","title":"Cinema"},{"key":"11","type":"artist"},{"key":"12","type":"photo"},{"key":"2","type":"show","title":"TV Shows"},{"key":"4","type":"show","title":"Anime"},{"key":"6","type":"movie","title":"Empty"}]}})
            }
            (
                "GET",
                "/library/sections/10/all"
                | "/library/sections/11/all"
                | "/library/sections/12/all",
            ) => {
                let (kind, part) = match path {
                    "/library/sections/10/all" => ("movie", "/movie.mp4"),
                    "/library/sections/11/all" => ("track", "/tone.mp3"),
                    _ => ("photo", "/still.png"),
                };
                let params: std::collections::HashMap<_, _> =
                    url::form_urlencoded::parse(query.as_bytes()).collect();
                let start = params["X-Plex-Container-Start"].parse::<usize>()?;
                let items: Vec<_> = (start..125)
                    .take(60)
                    .map(|i| {
                        let key = format!("{kind}-{i}");
                        playable(&key, kind, &key, part)["MediaContainer"]["Metadata"][0].take()
                    })
                    .collect();
                json!({"MediaContainer":{"Metadata":items,"offset":start,"totalSize":125}})
            }
            ("GET", "/library/sections") => {
                json!({"MediaContainer":{"Directory":[{"key":"1","type":"movie"},{"key":"2","type":"show"},{"key":"4","type":"artist"},{"key":"5","type":"photo"}]}})
            }
            ("GET", "/library/sections/1/all") => {
                assert_eq!(
                    query,
                    format!(
                        "type=1&sort=addedAt:desc&X-Plex-Container-Start={movie_pages}&X-Plex-Container-Size=120"
                    )
                );
                // Simulate a server-side page cap below the requested size.
                let mut page = match movie_pages {
                    0 if clip.is_some() => {
                        playable("101", "movie", "First Light", "/library/parts/42/video.mp4")
                    }
                    0 => playable("101", "movie", "First Light", "/movie.m3u8"),
                    1 => playable("102", "movie", "Second Light", "/second.m3u8"),
                    _ => return Err("read past totalSize".into()),
                };
                page["MediaContainer"]["totalSize"] = json!(2);
                page["MediaContainer"]["offset"] = json!(movie_pages);
                page["MediaContainer"]["Metadata"][0]["thumb"] =
                    json!(format!("/thumb/{movie_pages}"));
                page["MediaContainer"]["Metadata"][0]["art"] = json!("/art/0");
                movie_pages += 1;
                page
            }
            ("GET", "/library/sections/2/all") => {
                assert!(query.starts_with("type=2&"));
                let params: std::collections::HashMap<_, _> =
                    url::form_urlencoded::parse(query.as_bytes()).collect();
                let start = params["X-Plex-Container-Start"].parse::<usize>()?;
                let limit = params["X-Plex-Container-Size"].parse::<usize>()?;
                // A mixed library response with one large series and a server-side page cap.
                let episode = playable("203", "episode", "Orbit", "/tv.m3u8");
                let items:Vec<_>=(start..241).take(limit.min(80)).map(|index|{
                    if index<120 {
                        let mut item=episode["MediaContainer"]["Metadata"][0].clone();
                        item["ratingKey"]=json!(format!("episode-{index}"));
                        item["grandparentRatingKey"]=json!("show-120");
                        item
                    }else{
                        json!({"type":"show","ratingKey":format!("show-{index}"),"title":format!("Series {index}")})
                    }
                }).collect();
                json!({"MediaContainer":{"Metadata":items,"offset":start,"totalSize":241}})
            }
            ("GET", "/library/sections/4/all") if extended_library => {
                json!({"MediaContainer":{"Metadata":[{"ratingKey":"anime","type":"show","title":"Anime series"}],"totalSize":1}})
            }
            ("GET", "/library/sections/6/all") => json!({"MediaContainer":{"Metadata":[]}}),
            ("GET", "/library/sections/4/all") => playable("403", "track", "Track", "/tone.mp3"),
            ("GET", "/library/sections/5/all") => playable("502", "photo", "Photo", "/still.png"),
            ("GET", "/photo/:/transcode") => {
                let (width, height) = match query {
                    "width=1920&height=1080&minSize=1&upscale=1&url=%2Fart%2F0" => (16, 9),
                    "width=256&height=384&minSize=1&upscale=1&url=%2Fposter" => (4, 6),
                    "width=256&height=384&minSize=1&upscale=1&url=%2Fthumb%2F0" => (2, 3),
                    "width=256&height=384&minSize=1&upscale=1&url=%2Fthumb%2F1" => {
                        write!(
                            stream,
                            "HTTP/1.1 302 Found\r\nLocation: /unexpected\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                        )?;
                        continue;
                    }
                    _ => return Err(format!("unexpected transcode parameters {query}").into()),
                };
                let mut bytes = std::io::Cursor::new(Vec::new());
                image::DynamicImage::new_rgb8(width, height)
                    .write_to(&mut bytes, image::ImageFormat::Png)?;
                write!(
                    stream,
                    "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nContent-Type: image/png\r\nConnection: close\r\n\r\n",
                    bytes.get_ref().len()
                )?;
                stream.write_all(bytes.get_ref())?;
                continue;
            }
            ("GET", "/livetv/dvrs") => {
                json!({"MediaContainer":{"Dvr":[{"lineup":"dvr","epgIdentifier":"guide"},{"lineup":"other","epgIdentifier":"tv.plex.providers.epg.xmltv:73"},{"key":"77","lineup":"antenna"}]}})
            }
            ("GET", "/livetv/epg/channels") if query == "lineup=dvr" => {
                write!(
                    stream,
                    "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                )?;
                continue;
            }
            ("GET", "/livetv/epg/channels") if query == "lineup=other" => {
                json!({"MediaContainer":{"Channel":[{"key":"303","identifier":"station","title":"Weather","channelVcn":"5.2"},{"identifier":"304","title":"Sports","vcn":"7"}]}})
            }
            ("GET", "/livetv/epg/channels") if query == "lineup=antenna" => {
                json!({"MediaContainer":{"Channel":[{"id":"305","callSign":"KXYZ","vcn":"9.1"}]}})
            }
            ("POST", "/livetv/dvrs/77/channels/305/tune") => {
                json!({"MediaContainer":{"MediaSubscription":[{"MediaGrabOperation":[{"Metadata":{"key":"/livetv/sessions/abc","Media":[{"Part":[{"key":"/livetv/sessions/abc/1/index.m3u8"}]}]}}]}]}})
            }
            ("GET", "/guide/lineups/dvr/channels") => {
                json!({"MediaContainer":{"Channel":[{"id":"301","title":"TV"},{"id":"302","title":"News"}]}})
            }
            ("GET", "/guide/grid") => {
                grids += 1;
                assert!(!query.contains("channelGridKey"));
                // Episodes too, and by overlap: `type=1` or an exact start leaves a real guide blank.
                assert!(query.starts_with("type=1,4&beginsAt%3C="), "{query}");
                assert!(query.contains("&endsAt%3E="), "{query}");
                json!({"MediaContainer":{"Metadata":[{"ratingKey":"301","type":"clip","title":"On Air",
                "Media":[{"channelIdentifier":"301","onAir":true,"beginsAt":0,"endsAt":4102444800u64,"Part":[{"key":"/live.m3u8"}]}]}]}})
            }
            ("GET", "/tv.plex.providers.epg.xmltv:73/grid") => {
                grids += 1;
                write!(
                    stream,
                    "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                )?;
                continue;
            }
            ("GET", "/tv.plex.providers.epg.xmltv:73/hubs/onnow/all") => {
                json!({"MediaContainer":{"Hub":[{"Metadata":[{"ratingKey":"303","type":"clip","title":"Weather Now","Media":[{"channelIdentifier":"station","beginsAt":0,"endsAt":4102444800u64,"Part":[{"key":"/weather.m3u8"}]}]}]}]}})
            }
            ("POST", "/rooms") => {
                assert_eq!(movie_pages, 2);
                assert_eq!(grids, 2);
                let request: Value = serde_json::from_slice(&body)?;
                assert_eq!(request["sourceUri"], room["sourceUri"]);
                assert_eq!(request["users"], json!([2]));
                room.clone()
            }
            ("POST", "/rooms/room-1/invite") => {
                assert_eq!(
                    serde_json::from_slice::<Value>(&body)?,
                    json!({"users":[3,4]})
                );
                json!({})
            }
            ("GET", "/rooms") => json!({"rooms":[room]}),
            ("GET", "/rooms/room-1") | ("POST", "/rooms/room-1/join") => room.clone(),
            // The guest leaves first, and the room ends with the last one in it.
            ("DELETE", "/rooms/room-1") if guest.is_some() => {
                drop(guest.take());
                write!(
                    stream,
                    "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n"
                )?;
                continue;
            }
            ("DELETE", "/rooms/room-1") => {
                if requests.is_none() && (!selections.is_empty() || !stopped.is_empty()) {
                    assert_eq!(
                        selections,
                        [
                            // The first transcode already selected the default audio.
                            "audioStreamID=7&subtitleStreamID=9&allParts=1",
                            "subtitleStreamID=0&allParts=1",
                            "subtitleStreamID=8&allParts=1",
                            "subtitleStreamID=9&allParts=1",
                            "subtitleStreamID=0&allParts=1"
                        ]
                    );
                    assert_eq!(stopped.len(), 5);
                }
                write!(
                    stream,
                    "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n"
                )?;
                break;
            }
            // Titles read ahead while the pointer passes over them, which no test looks at.
            ("GET", path) if path.starts_with("/library/metadata/") => {
                write!(
                    stream,
                    "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                )?;
                continue;
            }
            _ => {
                eprintln!("The scripted server has no reply for {method} {target}");
                return Err(format!("unexpected {method} {path}").into());
            }
        };
        let payload = value.to_string();
        write!(
            stream,
            "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{payload}",
            payload.len()
        )?;
    }
    Ok(())
}
