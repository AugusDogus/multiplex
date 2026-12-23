//! Stateless MCP over loopback HTTP. Only the Rune thread touches DesktopState.
use crate::{
    live::Command,
    playback::SeekTarget,
    state::{DesktopState, Found, Row},
};
use serde_json::{Value, json};
use std::{
    io::{self, Read},
    sync::{Arc, mpsc},
    time::Duration,
};
use tiny_http::{Header, Method, Request, Response, Server};

type Answer = Result<Value, &'static str>;
pub(crate) struct Call {
    name: String,
    args: Value,
    reply: mpsc::SyncSender<Answer>,
}
pub(crate) struct Control {
    server: Arc<Server>,
    pub calls: mpsc::Receiver<Call>,
    sender: Option<mpsc::SyncSender<Call>>,
}

impl Control {
    pub fn bind(port: u16) -> io::Result<Self> {
        let server = Server::http(("127.0.0.1", port)).map_err(io::Error::other)?;
        let (tx, calls) = mpsc::sync_channel(8);
        Ok(Self {
            server: Arc::new(server),
            calls,
            sender: Some(tx),
        })
    }
    pub fn start(&mut self, wake: rune::Waker) {
        let Some(tx) = self.sender.take() else {
            return;
        };
        let server = self.server.clone();
        std::thread::spawn(move || {
            while let Ok(req) = server.recv() {
                let _ = serve(req, &tx, &wake);
            }
        });
    }
}
impl Drop for Control {
    fn drop(&mut self) {
        self.server.unblock();
    }
}

fn serve(mut req: Request, tx: &mpsc::SyncSender<Call>, wake: &rune::Waker) -> io::Result<()> {
    let header = |name: &'static str| {
        req.headers()
            .iter()
            .find(|h| h.field.equiv(name))
            .map(|h| h.value.as_str())
    };
    let host = header("Host").unwrap_or_default();
    if header("Origin").is_some()
        || !host
            .split(':')
            .next()
            .is_some_and(|h| matches!(h, "127.0.0.1" | "localhost"))
    {
        return req.respond(Response::empty(403));
    }
    if req.method() != &Method::Post || !matches!(req.url(), "/mcp" | "/") {
        return req.respond(Response::empty(405));
    }
    if !header("Content-Type").is_some_and(|v| v.split(';').next() == Some("application/json")) {
        return req.respond(Response::empty(415));
    }
    let mut bytes = Vec::new();
    req.as_reader().take(65537).read_to_end(&mut bytes)?;
    if bytes.len() > 65536 {
        return req.respond(Response::empty(413));
    }
    let request = serde_json::from_slice::<Value>(&bytes);
    let response = match request {
        Ok(v) if v["jsonrpc"] == "2.0" && v["method"].is_string() => {
            if v.get("id").is_none() {
                return req.respond(Response::empty(202));
            }
            rpc(&v, tx, wake)
        }
        Ok(_) => failure(&Value::Null, -32600, "Invalid request"),
        Err(_) => failure(&Value::Null, -32700, "Invalid JSON"),
    };
    let content = Header::from_bytes("Content-Type", "application/json")
        .map_err(|_| io::ErrorKind::InvalidInput)?;
    req.respond(Response::from_string(response.to_string()).with_header(content))
}
fn failure(id: &Value, code: i32, message: &str) -> Value {
    json!({"jsonrpc":"2.0","id":id,"error":{"code":code,"message":message}})
}
const TOOLS: [(&str, &str, &str); 9] = [
    (
        "get_state",
        "",
        "Read playback, selection, server names and current results",
    ),
    (
        "search",
        "query",
        "Open Plex search results. Read get_state after loading.",
    ),
    (
        "select_item",
        "rating_key",
        "Select a catalog or result item by Plex rating key",
    ),
    ("play", "", "Play the selection or resume playback"),
    ("pause", "", "Pause playback"),
    (
        "set_speed",
        "speed",
        "Set the solo playback speed multiplier",
    ),
    (
        "seek",
        "position_ms",
        "Seek to an absolute position in milliseconds",
    ),
    (
        "switch_server",
        "index",
        "Switch to a verified server by zero-based index",
    ),
    ("toggle_room", "", "Show or hide Watch Together"),
];
fn rpc(v: &Value, tx: &mpsc::SyncSender<Call>, wake: &rune::Waker) -> Value {
    let id = &v["id"];
    let method = v["method"].as_str().unwrap_or_default();
    let params = &v["params"];
    let result = match method {
        "initialize" => {
            json!({"protocolVersion":"2025-03-26","capabilities":{"tools":{}},"serverInfo":{"name":"mpx-desktop","version":env!("CARGO_PKG_VERSION")}})
        }
        "ping" => json!({}),
        "tools/list" => json!({"tools":TOOLS.map(|(name,arg,description)|{
            let mut schema=json!({"type":"object","properties":{},"additionalProperties":false});
            if !arg.is_empty(){
                schema["properties"][arg]=if arg=="speed" {json!({"type":"number","enum":crate::quality::Speed::RATES})}else if matches!(arg,"index"|"position_ms"){json!({"type":"integer","minimum":0})}else{json!({"type":"string","minLength":1})};
                schema["required"]=json!([arg]);
            }
            json!({"name":name,"description":description,"inputSchema":schema})
        })}),
        _ => {
            let tool = method == "tools/call";
            let (name, args) = if tool {
                (
                    params["name"].as_str().unwrap_or_default(),
                    &params["arguments"],
                )
            } else {
                (method, params)
            };
            let Some((_, arg, _)) = TOOLS.iter().find(|(n, _, _)| *n == name) else {
                return failure(id, -32601, "Unknown method or tool");
            };
            if (!args.is_null() && !args.is_object())
                || args.as_object().is_some_and(|o| o.keys().any(|k| k != arg))
            {
                return failure(id, -32602, "Invalid arguments");
            }
            let (reply, rx) = mpsc::sync_channel(1);
            if tx
                .try_send(Call {
                    name: name.to_owned(),
                    args: args.clone(),
                    reply,
                })
                .is_err()
            {
                return failure(id, -32000, "Desktop unavailable");
            }
            wake();
            match rx.recv_timeout(Duration::from_secs(3)) {
                Ok(Ok(data)) if tool => {
                    json!({"content":[{"type":"text","text":data.to_string()}]})
                }
                Ok(Ok(data)) => data,
                Ok(Err(message)) => return failure(id, -32602, message),
                Err(_) => return failure(id, -32000, "Desktop did not respond"),
            }
        }
    };
    json!({"jsonrpc":"2.0","id":id,"result":result})
}

/// Titles the search palette lists, with their place in it and the server each is on.
fn titles(s: &DesktopState) -> impl Iterator<Item = (usize, &str, &crate::metadata::Metadata)> {
    let hits = s.search_palette().map(|palette| palette.hits.as_slice());
    hits.unwrap_or_default()
        .iter()
        .enumerate()
        .filter_map(|(i, hit)| match &hit.what {
            Found::Title(item) => Some((i, hit.server.as_str(), &**item)),
            Found::Person(_) => None,
        })
}

impl Call {
    pub fn apply(self, state: &mut DesktopState) {
        let result = self.run(state);
        let _ = self.reply.send(result);
    }
    fn run(&self, s: &mut DesktopState) -> Answer {
        let args = &self.args;
        match self.name.as_str() {
            "get_state" => {
                let player=s.player.as_ref().map(|(title,t)|json!({"title":title,"rating_key":t.media_key,"position_ms":t.position_ms,"duration_ms":t.duration_ms,"paused":s.is_paused(),"speed":t.playback_rate,"frames":t.presented_frames}));
                let results: Vec<_> = titles(s)
                    .map(|(_, server, item)| {
                        json!({"rating_key":item.rating_key,"title":item.title,"server":server})
                    })
                    .collect();
                return Ok(
                    json!({"server":s.server_name,"servers":s.servers.iter().map(|server| &server.name).collect::<Vec<_>>(),"selection":s.featured_item().map(|item|item.key()),"title":s.active_title,"player":player,"room_visible":s.is_room_visible(),"results":results}),
                );
            }
            _ if s.server_name.is_none() => return Err("Sign in and wait for the library"),
            "search" => {
                let q = args["query"]
                    .as_str()
                    .map(str::trim)
                    .filter(|q| !q.is_empty() && q.len() <= 512)
                    .ok_or("Supply a search query")?;
                s.search_for(q);
            }
            "select_item" => {
                let key = args["rating_key"].as_str().ok_or("Supply a rating key")?;
                let found = titles(s).find(|(_, _, item)| item.rating_key == key);
                if let Some(index) = found.map(|(index, _, _)| index) {
                    s.choose_row(Row::Hit(index));
                } else if let Some((tab, index)) = s.show_position(key) {
                    s.select_tile(tab, index);
                } else {
                    let (tab, index) = s
                        .shelves
                        .iter()
                        .enumerate()
                        .find_map(|(tab, shelf)| {
                            shelf
                                .items
                                .iter()
                                .position(|i| i.key() == key)
                                .map(|i| (tab, i))
                        })
                        .ok_or("Item not found")?;
                    s.browse(tab, index);
                }
            }
            "play" if s.player.is_some() => s.send(Command::Pause(false)),
            "play" if s.featured_item().is_some() => s.play_selected(),
            "set_speed" if s.player.is_some() => {
                if !s.room.room_id.is_empty() {
                    return Err("Playback speed is controlled by SyncPlay");
                }
                let speed = args["speed"]
                    .as_f64()
                    .and_then(crate::quality::Speed::new)
                    .ok_or("Choose 0.5, 0.75, 1, 1.25, 1.5, 1.75 or 2")?;
                s.send(Command::Configure(crate::in_window::Setting::Speed(speed)));
            }
            "pause" if s.player.is_some() => s.send(Command::Pause(true)),
            "seek" if s.player.is_some() => s.seek(SeekTarget::Absolute(
                args["position_ms"].as_u64().ok_or("Supply position_ms")?,
            )),
            "switch_server" => {
                let i = args["index"]
                    .as_u64()
                    .and_then(|i| usize::try_from(i).ok())
                    .filter(|i| *i < s.servers.len())
                    .ok_or("Invalid server index")?;
                s.send(Command::Switch(i));
            }
            "toggle_room" => s.toggle_room_panel(),
            _ => return Err("Select an item or start playback first"),
        }
        Ok(json!({"accepted":true}))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn loopback_mcp_routes_calls_without_exporting_private_state()
    -> Result<(), Box<dyn std::error::Error>> {
        let mut control = Control::bind(0)?;
        let addr = control.server.server_addr().to_ip().ok_or("not TCP")?;
        assert!(addr.ip().is_loopback());
        let url = format!("http://{addr}/mcp");
        control.start(Arc::new(|| {}));
        let post = |body: Value| -> Result<Value, ureq::Error> {
            ureq::post(&url).send_json(body)?.body_mut().read_json()
        };
        let tools = post(json!({"jsonrpc":"2.0","id":1,"method":"tools/list"}))?;
        assert_eq!(tools["result"]["tools"].as_array().map(Vec::len), Some(9));
        let bad = ureq::post(&url)
            .header("Origin", "https://example.org")
            .send_json(json!({}));
        assert!(matches!(bad, Err(ureq::Error::StatusCode(403))));
        let mut state = DesktopState::demo();
        state.server_name = Some("Test".into());
        state.status = "private-status".into();
        let visible = state.is_room_visible();
        std::thread::scope(|scope| -> Result<(), Box<dyn std::error::Error>> {
            let requests=scope.spawn(||{
                post(json!({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"toggle_room"}}))?;
                post(json!({"jsonrpc":"2.0","id":3,"method":"get_state"}))
            });
            for _ in 0..2 {
                control
                    .calls
                    .recv_timeout(Duration::from_secs(3))?
                    .apply(&mut state);
            }
            let response = requests.join().map_err(|_| "client thread")??;
            assert_eq!(response["result"]["room_visible"], !visible);
            assert!(!response.to_string().contains("private-status"));
            Ok(())
        })
    }
}
