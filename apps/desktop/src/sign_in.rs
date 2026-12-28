//! Signing in on Plex's own page, in the browser. The worker keeps a PIN ready so that a press opens
//! the page at once, then asks Plex until someone has signed in on it.
use std::{
    sync::{
        Arc, Mutex, PoisonError,
        atomic::{AtomicBool, Ordering},
        mpsc::{Receiver, RecvTimeoutError},
    },
    thread,
    time::{Duration, Instant, SystemTime},
};

use mpx_tokens::{Palette, Tier, primitive, typography};
use tiny_http::{Header, Method, Request, Response, Server};

use crate::{
    live::{Command, Update},
    net::{Client, Error, Pin, Result},
    state::SignIn,
    tokens::{desktop_palette, space},
};

/// How often Plex is asked whether someone has signed in.
const CHECK_EVERY: Duration = Duration::from_secs(2);
/// How long to wait before asking for a PIN again when Plex did not answer.
const RETRY_AFTER: Duration = Duration::from_secs(10);
/// A PIN nobody has used yet is replaced this long before it expires, to leave time to sign in.
const TIME_TO_SIGN_IN: Duration = Duration::from_secs(300);
/// The longest wait before looking at the clock again: a computer that slept wakes to an old PIN.
const CLOCK_EVERY: Duration = Duration::from_secs(30);
/// How soon a visit to the return page is noticed.
const VISIT_EVERY: Duration = Duration::from_millis(100);
/// How long the return page stays up for a browser that has yet to get there.
const LINGER: Duration = Duration::from_secs(10);
const RETURN_PATH: &str = "/signed-in";

enum Heard {
    Pressed,
    Canceled,
    /// The app is closing.
    Closed,
    Nothing,
}

/// What the viewer does until `until`. Without a time, waits for as long as it takes.
fn hear(rx: &Receiver<Command>, until: Option<Instant>) -> Heard {
    loop {
        let command = match until {
            Some(until) => rx.recv_timeout(until.saturating_duration_since(Instant::now())),
            None => rx.recv().map_err(|_| RecvTimeoutError::Disconnected),
        };
        match command {
            Ok(Command::SignIn) => return Heard::Pressed,
            Ok(Command::CancelSignIn) => return Heard::Canceled,
            Ok(Command::Stop) | Err(RecvTimeoutError::Disconnected) => return Heard::Closed,
            Err(RecvTimeoutError::Timeout) => return Heard::Nothing,
            Ok(_) => {}
        }
    }
}

struct Prepared {
    pin: Pin,
    /// By the wall clock, which goes on while the computer sleeps.
    issued: SystemTime,
}

impl Prepared {
    fn request(client: &Client) -> Result<Self> {
        let issued = SystemTime::now();
        let pin = client.pin()?;
        if client.is_self_approving() {
            client.approve_local(&pin)?;
        }
        Ok(Self { pin, issued })
    }

    /// Time until the PIN expires, or `None` when Plex did not say.
    fn left(&self) -> Option<Duration> {
        let life = Duration::from_secs(self.pin.expires_in?);
        Some(life.saturating_sub(self.issued.elapsed().unwrap_or_default()))
    }

    fn is_expired(&self) -> bool {
        self.left().is_some_and(|left| left.is_zero())
    }

    /// Time until the PIN is too old to start signing in with.
    fn fresh(&self) -> Option<Duration> {
        let life = Duration::from_secs(self.pin.expires_in?);
        Some(self.left()?.saturating_sub(TIME_TO_SIGN_IN.min(life / 2)))
    }

    /// Waits for a press while the PIN is still good to use.
    fn wait_for_press(&self, rx: &Receiver<Command>) -> Heard {
        loop {
            let fresh = self.fresh().unwrap_or(CLOCK_EVERY);
            if fresh.is_zero() {
                return Heard::Nothing;
            }
            match hear(rx, Some(Instant::now() + fresh.min(CLOCK_EVERY))) {
                Heard::Nothing => {}
                heard => return heard,
            }
        }
    }
}

enum Browsed {
    Approved(String),
    Expired,
    Canceled,
    Closed,
}

/// Whether the same request may well succeed a little later.
fn may_pass(error: &Error) -> bool {
    matches!(
        error,
        Error::Transport(_) | Error::Status(_, 429 | 500..=599)
    )
}

/// The account token, once someone has signed in on Plex's page. `None` means the app is closing.
pub(crate) fn link(
    client: &Client,
    rx: &Receiver<Command>,
    send: &dyn Fn(Update),
) -> Result<Option<String>> {
    // The emulator has nobody to press or approve, so it starts as if someone had.
    let alone = client.is_self_approving();
    let mut pressed = alone;
    let mut failed = false;
    send(Update::SignIn(if alone {
        SignIn::Opening(None)
    } else {
        SignIn::Welcome
    }));
    loop {
        // Its next PIN would undo a Cancel by itself.
        while alone && !pressed {
            match hear(rx, None) {
                Heard::Pressed => pressed = true,
                Heard::Closed => return Ok(None),
                Heard::Canceled | Heard::Nothing => {}
            }
        }
        let prepared = match Prepared::request(client) {
            Ok(prepared) => prepared,
            Err(error) if may_pass(&error) => {
                failed = true;
                // A browser that opens long after the press would come out of nowhere.
                pressed = alone;
                send(Update::SignInDelayed(delay(&error)));
                match hear(rx, Some(Instant::now() + RETRY_AFTER)) {
                    Heard::Pressed => pressed = true,
                    Heard::Canceled => pressed = false,
                    Heard::Closed => return Ok(None),
                    Heard::Nothing => {}
                }
                continue;
            }
            Err(error) => return Err(error),
        };
        if std::mem::take(&mut failed) {
            send(Update::Status(String::new()));
        }
        if !pressed {
            match prepared.wait_for_press(rx) {
                Heard::Pressed => pressed = true,
                Heard::Closed => return Ok(None),
                Heard::Canceled | Heard::Nothing => continue,
            }
            // It got old while the computer slept.
            if prepared.fresh().is_some_and(|fresh| fresh.is_zero()) {
                continue;
            }
        }
        pressed = false;
        match browse(client, &prepared, rx, send)? {
            Browsed::Approved(token) => return Ok(Some(token)),
            Browsed::Closed => return Ok(None),
            Browsed::Expired => send(Update::SignIn(SignIn::Expired)),
            // Its page may still be open in the browser, and must not sign anyone in any more.
            Browsed::Canceled => {}
        }
    }
}

fn delay(error: &Error) -> String {
    let why = match error {
        Error::Status(_, status) => {
            format!("Plex cannot sign you in right now (HTTP {status}).")
        }
        _ => "Plex cannot be reached. Check your connection.".into(),
    };
    format!("{why} Multiplex keeps trying.")
}

/// Has the page opened, then waits for someone to sign in on it.
fn browse(
    client: &Client,
    prepared: &Prepared,
    rx: &Receiver<Command>,
    send: &dyn Fn(Update),
) -> Result<Browsed> {
    let mut back = None;
    let mut address = None;
    if !client.is_self_approving() {
        // Without it the browser stays on Plex's page, and asking Plex is enough.
        back = ReturnPage::open().ok();
        let forward = back.as_ref().map(ReturnPage::address);
        address = Some(client.sign_in_page(&prepared.pin, forward.as_deref()));
    }
    let show = || {
        if let Some(address) = &address {
            send(Update::SignInPage(address.clone()));
        }
    };
    show();
    let mut returned = false;
    loop {
        if prepared.is_expired() {
            return Ok(Browsed::Expired);
        }
        match client.poll_token(&prepared.pin) {
            Ok(Some(token)) => {
                if let Some(back) = back {
                    back.linger();
                }
                return Ok(Browsed::Approved(token));
            }
            Ok(None) => {}
            Err(Error::PinExpired) => return Ok(Browsed::Expired),
            // The page is still good when one check of it gets lost.
            Err(error) if may_pass(&error) => {}
            Err(error) => return Err(error),
        }
        let due = Instant::now() + CHECK_EVERY;
        while Instant::now() < due {
            match hear(rx, Some(due.min(Instant::now() + VISIT_EVERY))) {
                Heard::Pressed => show(),
                Heard::Canceled => return Ok(Browsed::Canceled),
                Heard::Closed => return Ok(Browsed::Closed),
                Heard::Nothing => {}
            }
            // Plex has sent the browser back, so it has the answer now. Only the first visit counts,
            // or any page in the browser could keep this asking.
            if !returned && back.as_ref().is_some_and(ReturnPage::is_visited) {
                returned = true;
                break;
            }
        }
    }
}

/// The page Plex sends the browser to afterwards, served from this computer to this computer. It
/// takes nothing from its address and knows nothing: a visit only means that Plex is worth asking.
/// Closes when dropped.
struct ReturnPage {
    port: u16,
    visited: Arc<AtomicBool>,
    /// When to stop serving, once that is known.
    closes: Arc<Mutex<Option<Instant>>>,
}

impl ReturnPage {
    fn open() -> std::io::Result<Self> {
        let server = Server::http(("127.0.0.1", 0)).map_err(std::io::Error::other)?;
        let port = server
            .server_addr()
            .to_ip()
            .ok_or(std::io::ErrorKind::AddrNotAvailable)?
            .port();
        let page = Self {
            port,
            visited: Arc::default(),
            closes: Arc::default(),
        };
        let (visited, closes) = (page.visited.clone(), page.closes.clone());
        thread::spawn(move || {
            loop {
                match server.recv_timeout(VISIT_EVERY) {
                    Ok(Some(request)) => {
                        if answer(request, port) {
                            visited.store(true, Ordering::Release);
                        }
                    }
                    Ok(None) => {}
                    Err(_) => return,
                }
                let closes = *closes.lock().unwrap_or_else(PoisonError::into_inner);
                if closes.is_some_and(|at| visited.load(Ordering::Acquire) || Instant::now() >= at)
                {
                    return;
                }
            }
        });
        Ok(page)
    }

    fn address(&self) -> String {
        format!("http://127.0.0.1:{}{RETURN_PATH}", self.port)
    }

    fn is_visited(&self) -> bool {
        self.visited.load(Ordering::Acquire)
    }

    /// Plex can say that someone signed in before their browser gets here, so this stays up until it
    /// does, for a while.
    fn linger(self) {
        self.close_at(Instant::now() + LINGER);
    }

    fn close_at(&self, at: Instant) {
        self.closes
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .get_or_insert(at);
    }
}

impl Drop for ReturnPage {
    fn drop(&mut self) {
        self.close_at(Instant::now());
    }
}

/// Whether the request got the page.
fn answer(request: Request, port: u16) -> bool {
    let here = format!("127.0.0.1:{port}");
    let is_here = request
        .headers()
        .iter()
        .any(|header| header.field.equiv("Host") && header.value.as_str() == here);
    let path = request.url().split('?').next();
    if !is_here || request.method() != &Method::Get || path != Some(RETURN_PATH) {
        let _ = request.respond(Response::empty(404));
        return false;
    }
    let mut response = Response::from_string(return_html());
    for (name, value) in [
        ("Content-Type", "text/html; charset=utf-8"),
        ("Cache-Control", "no-store"),
        (
            "Content-Security-Policy",
            "default-src 'none'; style-src 'unsafe-inline'",
        ),
        ("Referrer-Policy", "no-referrer"),
        ("Connection", "close"),
    ] {
        if let Ok(header) = Header::from_bytes(name, value) {
            response.add_header(header);
        }
    }
    request.respond(response).is_ok()
}

fn return_html() -> String {
    let colors = |palette: Palette| {
        format!(
            "background:#{:08x};color:#{:08x}",
            palette.canvas.packed(),
            palette.text_primary.packed()
        )
    };
    format!(
        "<!doctype html>\n<html lang=\"en\">\n<meta charset=\"utf-8\">\n\
         <meta name=\"viewport\" content=\"width=device-width\">\n\
         <title>Signed in to Multiplex</title>\n\
         <style>\n\
         body{{margin:0;min-height:100vh;display:grid;place-content:center;text-align:center;\
         gap:{gap}px;padding:{pad}px;box-sizing:border-box;\
         font-family:system-ui,sans-serif;font-weight:{weight};{dark}}}\n\
         h1,p{{margin:0}}\n\
         @media(prefers-color-scheme:light){{body{{{light}}}}}\n\
         </style>\n\
         <h1>You are signed in</h1>\n\
         <p>You can close this tab and go back to Multiplex.</p>\n\
         </html>\n",
        gap = space::SM,
        pad = primitive::SHEET_RADIUS_PX,
        weight = typography::weight(Tier::Tier1),
        dark = colors(desktop_palette(false)),
        light = colors(desktop_palette(true)),
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{Value, json};
    use std::{
        io::{Read, Write},
        net::TcpStream,
        sync::mpsc::{self, Sender},
    };

    type TestResult<T = ()> = std::result::Result<T, Box<dyn std::error::Error>>;

    /// A stand-in for plex.tv that hands out numbered PINs and records what it is asked.
    struct Plex {
        origin: String,
        asked: Receiver<String>,
    }

    impl Plex {
        /// `check` answers each check of a PIN, given its number and what is known about it.
        fn new(
            life: u64,
            mut create: impl FnMut() -> u16 + Send + 'static,
            mut check: impl FnMut(u64, &mut Value) -> u16 + Send + 'static,
        ) -> TestResult<Self> {
            let server = Server::http("127.0.0.1:0").map_err(|e| e.to_string())?;
            let origin = format!("http://{}", server.server_addr());
            let (tx, asked) = mpsc::channel();
            thread::spawn(move || {
                let mut last = 0;
                for request in server.incoming_requests() {
                    let line = format!("{} {}", request.method(), request.url());
                    let id = request
                        .url()
                        .strip_prefix("/api/v2/pins/")
                        .and_then(|rest| rest.split('?').next()?.parse().ok());
                    let mut status = 200;
                    let mut pin = json!({"authToken":null,"expiresIn":life});
                    let id = id.unwrap_or_else(|| {
                        status = create();
                        last += u64::from(status == 200);
                        last
                    });
                    pin["id"] = json!(id);
                    pin["code"] = json!(format!("strong code/{id}"));
                    if request.method() == &Method::Get {
                        status = check(id, &mut pin);
                    }
                    let _ = tx.send(line);
                    let reply = Response::from_string(pin.to_string()).with_status_code(status);
                    let _ = request.respond(reply);
                }
            });
            Ok(Self { origin, asked })
        }

        fn created(&self, within: Duration) -> bool {
            let until = Instant::now() + within;
            while let Ok(line) = self
                .asked
                .recv_timeout(until.saturating_duration_since(Instant::now()))
            {
                if line == "POST /api/v2/pins?strong=true" {
                    return true;
                }
            }
            false
        }
    }

    struct Viewer {
        commands: Sender<Command>,
        updates: Receiver<Update>,
        worker: thread::JoinHandle<Result<Option<String>>>,
    }

    impl Viewer {
        fn on(plex: &Plex) -> TestResult<Self> {
            let client = Client::new(Some(&plex.origin))?.approved_by_a_person();
            let (commands, rx) = mpsc::channel();
            let (tx, updates) = mpsc::channel();
            let worker = thread::spawn(move || {
                link(&client, &rx, &|update| {
                    let _ = tx.send(update);
                })
            });
            let viewer = Self {
                commands,
                updates,
                worker,
            };
            assert!(matches!(viewer.next()?, Update::SignIn(SignIn::Welcome)));
            Ok(viewer)
        }

        fn next(&self) -> TestResult<Update> {
            Ok(self.updates.recv_timeout(Duration::from_secs(5))?)
        }

        /// Presses the button, and gives what is in the address that opens.
        fn press(&self) -> TestResult<Page> {
            self.commands.send(Command::SignIn)?;
            match self.next()? {
                Update::SignInPage(address) => Page::read(&address),
                _ => Err("no page opened".into()),
            }
        }

        fn token(self) -> TestResult<Option<String>> {
            Ok(self.worker.join().map_err(|_| "worker")??)
        }

        fn close(self) -> TestResult {
            self.commands.send(Command::Stop)?;
            assert_eq!(self.token()?, None);
            Ok(())
        }
    }

    struct Page {
        code: String,
        forward: url::Url,
    }

    impl Page {
        fn read(address: &str) -> TestResult<Self> {
            let query = address
                .strip_prefix("https://app.plex.tv/auth#?")
                .ok_or("not Plex's page")?;
            let part = |name: &str| {
                url::form_urlencoded::parse(query.as_bytes())
                    .find(|(key, _)| key == name)
                    .map(|(_, value)| value.into_owned())
                    .ok_or_else(|| format!("no {name}"))
            };
            Ok(Self {
                code: part("code")?,
                forward: part("forwardUrl")?.parse()?,
            })
        }

        fn visit(&self) -> std::io::Result<String> {
            let port = self.forward.port().unwrap_or_default();
            get(port, self.forward.path(), &format!("127.0.0.1:{port}"))
        }

        fn closes(&self) -> bool {
            (0..50).any(|_| {
                thread::sleep(Duration::from_millis(50));
                let port = self.forward.port().unwrap_or_default();
                TcpStream::connect(("127.0.0.1", port)).is_err()
            })
        }
    }

    fn get(port: u16, path: &str, host: &str) -> std::io::Result<String> {
        let mut stream = TcpStream::connect(("127.0.0.1", port))?;
        write!(
            stream,
            "GET {path} HTTP/1.1\r\nHost: {host}\r\nConnection: close\r\n\r\n"
        )?;
        let mut reply = String::new();
        stream.read_to_string(&mut reply)?;
        Ok(reply)
    }

    #[test]
    fn a_press_opens_the_page_of_a_pin_that_was_ready() -> TestResult {
        let mut checks = 0;
        let plex = Plex::new(
            1800,
            || 200,
            move |_, pin| {
                checks += 1;
                // One check gets lost on the way.
                if checks == 1 {
                    return 503;
                }
                pin["authToken"] = json!("account");
                200
            },
        )?;
        let viewer = Viewer::on(&plex)?;
        assert!(plex.created(Duration::from_secs(5)));
        // Nobody can have signed in yet, so nothing opens and Plex is not asked.
        assert!(
            viewer
                .updates
                .recv_timeout(Duration::from_millis(300))
                .is_err()
        );
        assert!(plex.asked.try_recv().is_err());

        let page = viewer.press()?;
        assert_eq!(page.code, "strong code/1");
        assert_eq!(viewer.token()?.as_deref(), Some("account"));
        for line in plex.asked.try_iter() {
            assert_eq!(line, "GET /api/v2/pins/1?code=strong+code%2F1");
        }
        Ok(())
    }

    #[test]
    fn coming_back_from_plex_has_it_asked_at_once() -> TestResult {
        let approved = Arc::new(AtomicBool::new(false));
        let known = approved.clone();
        let plex = Plex::new(
            1800,
            || 200,
            move |_, pin| {
                if known.load(Ordering::Acquire) {
                    pin["authToken"] = json!("account");
                }
                200
            },
        )?;
        let viewer = Viewer::on(&plex)?;
        let page = viewer.press()?;
        assert_eq!(page.forward.host_str(), Some("127.0.0.1"));
        assert_eq!(page.forward.query(), None);
        // The first check found nothing. The next is two seconds away.
        while !plex
            .asked
            .recv_timeout(Duration::from_secs(5))?
            .starts_with("GET")
        {}
        approved.store(true, Ordering::Release);
        let came_back = Instant::now();
        let reply = page.visit()?;
        assert!(reply.starts_with("HTTP/1.1 200"), "{reply}");
        assert!(reply.contains("You are signed in") && reply.contains("close this tab"));
        assert!(!reply.contains("strong code"));
        assert_eq!(viewer.token()?.as_deref(), Some("account"));
        assert!(
            came_back.elapsed() < CHECK_EVERY / 2,
            "waited for the next check"
        );
        assert!(page.closes());
        Ok(())
    }

    #[test]
    fn a_browser_that_comes_back_late_still_finds_the_page() -> TestResult {
        let plex = Plex::new(
            1800,
            || 200,
            |_, pin| {
                pin["authToken"] = json!("account");
                200
            },
        )?;
        let viewer = Viewer::on(&plex)?;
        let page = viewer.press()?;
        assert_eq!(viewer.token()?.as_deref(), Some("account"));
        thread::sleep(VISIT_EVERY * 4);
        assert!(page.visit()?.contains("You are signed in"));
        assert!(page.closes());
        Ok(())
    }

    #[test]
    fn the_return_page_is_all_that_is_served() -> TestResult {
        let page = ReturnPage::open()?;
        let here = format!("127.0.0.1:{}", page.port);
        for (path, host) in [
            ("/", here.as_str()),
            ("/signed-in/more", here.as_str()),
            // A name that some other site points at this computer.
            (RETURN_PATH, "example.com"),
        ] {
            assert!(get(page.port, path, host)?.starts_with("HTTP/1.1 404"));
        }
        assert!(!page.is_visited());
        // Whatever an address carries is neither read nor shown.
        let reply = get(page.port, "/signed-in?token=secret", &here)?;
        assert!(reply.starts_with("HTTP/1.1 200") && !reply.contains("secret"));
        // Noted just after the reply is out.
        assert!((0..50).any(|_| {
            thread::sleep(Duration::from_millis(20));
            page.is_visited()
        }));
        Ok(())
    }

    #[test]
    fn a_pin_nobody_used_is_replaced_in_silence() -> TestResult {
        let plex = Plex::new(2, || 200, |_, _| 200)?;
        let viewer = Viewer::on(&plex)?;
        assert!(plex.created(Duration::from_secs(5)));
        assert!(plex.created(Duration::from_secs(5)));
        assert!(viewer.updates.try_recv().is_err());
        assert_ne!(viewer.press()?.code, "strong code/1");
        viewer.close()
    }

    #[test]
    fn a_pin_that_expires_in_the_browser_says_so_and_the_next_is_ready() -> TestResult {
        // By the clock, and by what Plex says of it.
        for (life, status) in [(4, 200), (1800, 404)] {
            let plex = Plex::new(
                life,
                || 200,
                move |id, _| if id == 1 { status } else { 200 },
            )?;
            let viewer = Viewer::on(&plex)?;
            let page = viewer.press()?;
            assert_eq!(page.code, "strong code/1");
            assert!(matches!(viewer.next()?, Update::SignIn(SignIn::Expired)));
            assert!(page.closes());
            assert_eq!(viewer.press()?.code, "strong code/2");
            viewer.close()?;
        }
        Ok(())
    }

    #[test]
    fn cancel_gives_up_the_page_that_was_opened() -> TestResult {
        let canceled = Arc::new(AtomicBool::new(false));
        let known = canceled.clone();
        let plex = Plex::new(
            1800,
            || 200,
            move |id, pin| {
                // Someone signs in on the canceled page after all.
                if id == 1 && known.load(Ordering::Acquire) {
                    pin["authToken"] = json!("too late");
                }
                200
            },
        )?;
        let viewer = Viewer::on(&plex)?;
        let page = viewer.press()?;
        viewer.commands.send(Command::CancelSignIn)?;
        assert!(page.closes());
        canceled.store(true, Ordering::Release);
        assert!(viewer.updates.try_recv().is_err());
        assert_eq!(viewer.press()?.code, "strong code/2");
        thread::sleep(CHECK_EVERY + VISIT_EVERY);
        viewer.close()
    }

    #[test]
    fn a_press_while_plex_is_away_opens_nothing_later() -> TestResult {
        let mut tries = 0;
        let plex = Plex::new(
            1800,
            move || {
                tries += 1;
                if tries <= 2 { 503 } else { 200 }
            },
            |_, _| 200,
        )?;
        let viewer = Viewer::on(&plex)?;
        assert!(matches!(viewer.next()?, Update::SignInDelayed(_)));
        // A press tries again now, and that fails too.
        viewer.commands.send(Command::SignIn)?;
        assert!(
            matches!(viewer.next()?, Update::SignInDelayed(why) if why.contains("503") && why.contains("keeps trying"))
        );
        let reply = viewer.updates.recv_timeout(RETRY_AFTER * 2)?;
        assert!(matches!(reply, Update::Status(status) if status.is_empty()));
        assert!(
            viewer
                .updates
                .recv_timeout(Duration::from_millis(300))
                .is_err()
        );
        assert_eq!(viewer.press()?.code, "strong code/1");
        viewer.close()
    }
}
