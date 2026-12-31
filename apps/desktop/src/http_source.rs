//! Reads media over HTTP for playbin, in place of GStreamer's own `souphttpsrc`.
//!
//! libsoup before 3.6.6, which Ubuntu 24.04 ships, reads a null pointer when a request is cancelled
//! just as its headers arrive. Every seek and every close cancels one, and nothing outside libsoup
//! can choose the moment, so the player does not use it.
use crate::head_start::{self, HeadStart, Reserve};
use gstreamer::{self as gst, glib, prelude::*, subclass::prelude::*};
use gstreamer_base::{
    self as gst_base,
    prelude::*,
    subclass::{base_src::CreateSuccess, prelude::*},
};
use std::{
    io::{Read, Seek, SeekFrom},
    sync::{
        LazyLock, Mutex, MutexGuard, Once,
        atomic::{AtomicBool, Ordering},
        mpsc::{self, Receiver, SyncSender},
    },
    time::Duration,
};
use ureq::{Agent, ResponseExt, config::AutoHeaderValue, http::header};

/// How long a server may stay silent before the request counts as failed.
const SILENCE: Duration = Duration::from_secs(15);
/// How long to wait before a server that is away is asked again, while there is still picture to show.
const ASKS_AGAIN: Duration = Duration::from_secs(1);
/// Failures in a row, without a byte in between, before playback gives up.
const RETRIES: u32 = 3;
const BLOCK: usize = 64 * 1024;

fn agent() -> Agent {
    Agent::config_builder()
        .http_status_as_error(false)
        // A compressed body would not match the byte range that was asked for.
        .accept_encoding(AutoHeaderValue::None)
        .timeout_resolve(Some(SILENCE))
        .timeout_connect(Some(SILENCE))
        .timeout_per_read(Some(SILENCE))
        .build()
        .into()
}

/// Makes playbin, and the HLS demuxer inside it, read `http` and `https` through this source.
pub(crate) fn register() -> Result<(), glib::BoolError> {
    static ONCE: Once = Once::new();
    let mut result = Ok(());
    ONCE.call_once(|| {
        result = gst::Element::register(
            None,
            "mpxhttpsrc",
            gst::Rank::PRIMARY + 100,
            HttpSource::static_type(),
        );
    });
    result
}

glib::wrapper! {
    pub struct HttpSource(ObjectSubclass<imp::HttpSource>)
        @extends gst_base::PushSrc, gst_base::BaseSrc, gst::Element, gst::Object,
        @implements gst::URIHandler;
}

impl HttpSource {
    /// Lets the source see how the player that reads from it is doing.
    pub(crate) fn follow(&self, start: HeadStart, reserve: Reserve) {
        *lock(&self.imp().start) = Some(start);
        self.imp().reader.follow(reserve);
    }
}

/// What the headers said about the whole file.
#[derive(Clone, Default)]
pub(crate) struct Head {
    size: Option<u64>,
    ranges: bool,
    /// Where redirects led, for the relative addresses in a playlist.
    address: String,
}

pub(crate) enum Failure {
    /// The server answered, and asking again would not change the answer.
    Status(u16),
    /// The range starts after the last byte.
    PastEnd,
    /// The server did not honour the range.
    NoRanges,
    /// The connection failed or fell silent.
    Connection,
}

enum Message {
    Head(Head),
    Block(Vec<u8>),
    End,
    Failed(Failure),
    /// Ends a wait early. Only looked at together with `Cancel::flushing`.
    Wake,
}

/// One request, read on its own thread so that a silent server never holds up a close or a seek.
struct Fetch {
    /// Makes no other request at the same time, so shutting it down ends only this one.
    agent: Agent,
    messages: Receiver<Message>,
    over: bool,
}

impl Fetch {
    fn start(
        agent: Agent,
        uri: String,
        start: u64,
        stop: Option<u64>,
    ) -> (SyncSender<Message>, Self) {
        let (tx, messages) = mpsc::sync_channel(2);
        let (wake, reader) = (tx.clone(), agent.clone());
        std::thread::spawn(move || {
            if let Err(failure) = read(&reader, &uri, start, stop, &tx) {
                // Nobody listens any more after a close or a seek.
                let _ = tx.send(Message::Failed(failure));
            }
        });
        let over = false;
        (
            wake,
            Self {
                agent,
                messages,
                over,
            },
        )
    }
}

impl Drop for Fetch {
    /// Hangs up, so that a server still working on an answer nobody wants can stop.
    fn drop(&mut self) {
        if !self.over {
            self.agent.clone().shutdown();
        }
    }
}

fn read(
    agent: &Agent,
    uri: &str,
    start: u64,
    stop: Option<u64>,
    messages: &SyncSender<Message>,
) -> Result<(), Failure> {
    if let Some(path) = file(uri) {
        return read_file(&path, uri, start, messages);
    }
    let mut request = agent.get(uri);
    if start > 0 || stop.is_some() {
        // `stop` is the first byte not wanted. A range names the last one that is.
        let last = stop.map(|stop| stop.saturating_sub(1).to_string());
        let range = format!("bytes={start}-{}", last.unwrap_or_default());
        request = request.header(header::RANGE, range);
    }
    let response = request.call().map_err(|_| Failure::Connection)?;
    let status = response.status().as_u16();
    let text = |name| response.headers().get(name)?.to_str().ok();
    let size = match status {
        416 => return Err(Failure::PastEnd),
        206 => text(header::CONTENT_RANGE)
            .and_then(|range| range.rsplit_once('/'))
            .and_then(|(_, size)| size.parse().ok()),
        200..=299 if start > 0 => return Err(Failure::NoRanges),
        200..=299 => response.body().content_length(),
        status => return Err(Failure::Status(status)),
    };
    let playlist = start == 0 && stop.is_none() && head_start::is_playlist(uri);
    let mut head = Head {
        size,
        // A server may leave out that it serves ranges, but not that it does not.
        ranges: text(header::ACCEPT_RANGES).is_none_or(|v| !v.eq_ignore_ascii_case("none")),
        address: response.get_uri().to_string(),
    };
    if playlist {
        let mut body = response.into_body();
        let text = body.read_to_string().map_err(|_| Failure::Connection)?;
        let text = head_start::mark(&text).unwrap_or(text);
        head.size = Some(text.len() as u64);
        if messages.send(Message::Head(head)).is_err() {
            return Ok(());
        }
        return send_all(text.as_bytes(), messages);
    }
    if messages.send(Message::Head(head)).is_err() {
        return Ok(());
    }
    send_all(response.into_body().into_reader(), messages)
}

/// A downloaded file, for the source that needs more from it than GStreamer's own gives.
fn file(uri: &str) -> Option<std::path::PathBuf> {
    let uri = url::Url::parse(uri).ok()?;
    (uri.scheme() == "file").then(|| uri.to_file_path().ok())?
}

fn read_file(
    path: &std::path::Path,
    uri: &str,
    start: u64,
    messages: &SyncSender<Message>,
) -> Result<(), Failure> {
    let open = || {
        let mut file = std::fs::File::open(path)?;
        let size = file.metadata()?.len();
        file.seek(SeekFrom::Start(start))?;
        Ok::<_, std::io::Error>((file, size))
    };
    let (file, size) = open().map_err(|_| Failure::Connection)?;
    let head = Head {
        size: Some(size),
        ranges: true,
        address: uri.to_owned(),
    };
    if messages.send(Message::Head(head)).is_err() {
        return Ok(());
    }
    send_all(file, messages)
}

fn send_all(mut body: impl Read, messages: &SyncSender<Message>) -> Result<(), Failure> {
    let mut block = vec![0; BLOCK];
    loop {
        let len = body.read(&mut block).map_err(|_| Failure::Connection)?;
        let message = if len == 0 {
            Message::End
        } else {
            // Exactly as large as what arrived. Queues count that, not what is allocated.
            Message::Block(block[..len].to_vec())
        };
        if messages.send(message).is_err() || len == 0 {
            return Ok(());
        }
    }
}

pub(crate) fn lock<T>(mutex: &Mutex<T>) -> MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(|e| e.into_inner())
}

/// Where the reading stands. Held for as long as `next` waits.
#[derive(Default)]
struct Reading {
    position: u64,
    stop: Option<u64>,
    fetch: Option<Fetch>,
    failures: u32,
}

/// Lets another thread end the wait in `next`.
#[derive(Default)]
struct Cancel {
    flushing: bool,
    wake: Option<SyncSender<Message>>,
}

/// Why there is no next block.
pub(crate) enum Stopped {
    Flushing,
    End,
    Failed(Failure),
    /// What arrives is not what the source reads.
    Unreadable,
}

/// Reads one address from any byte, picks up where a dropped connection stopped, and can be told
/// to stop waiting from another thread.
#[derive(Default)]
pub(crate) struct Reader {
    pub uri: Mutex<Option<String>>,
    /// Known once the headers of the first request are in.
    pub head: Mutex<Option<Head>>,
    reading: Mutex<Reading>,
    cancel: Mutex<Cancel>,
    /// Holds the connection of a request that is over, for the next one.
    idle: Mutex<Option<Agent>>,
    reserve: Mutex<Reserve>,
}

impl Reader {
    /// Lets the reader see whether what plays still lasts without the server.
    pub fn follow(&self, reserve: Reserve) {
        *lock(&self.reserve) = reserve;
    }
    /// Forgets what was read. The first request waits for `next`.
    pub fn reset(&self) {
        lock(&self.cancel).wake = None;
        *lock(&self.head) = None;
        *lock(&self.reading) = Reading::default();
    }
    pub fn is_seekable(&self) -> bool {
        let head = lock(&self.head);
        head.as_ref().is_some_and(|h| h.ranges && h.size.is_some())
    }
    pub fn size(&self) -> Option<u64> {
        lock(&self.head).as_ref()?.size
    }
    pub fn set_flushing(&self, flushing: bool) {
        let mut cancel = lock(&self.cancel);
        cancel.flushing = flushing;
        if let Some(wake) = cancel.wake.as_ref().filter(|_| flushing) {
            // When the channel is full there is something to read, so nobody waits.
            let _ = wake.try_send(Message::Wake);
        }
    }
    pub fn seek(&self, start: u64, stop: Option<u64>) {
        let mut reading = lock(&self.reading);
        if (reading.position, reading.stop) != (start, stop) {
            *reading = Reading {
                position: start,
                stop,
                ..Reading::default()
            };
        }
    }
    /// Everything from `start` up to `len` bytes on, or to the end.
    pub fn look(&self, start: u64, len: u64) -> Result<Vec<u8>, Stopped> {
        self.seek(start, Some(start + len));
        let mut data = Vec::new();
        loop {
            match self.next() {
                Ok((_, block)) => data.extend_from_slice(&block),
                Err(Stopped::End) => return Ok(data),
                Err(stopped) => return Err(stopped),
            }
        }
    }
    /// The next block and its offset.
    pub fn next(&self) -> Result<(u64, Vec<u8>), Stopped> {
        let mut reading = lock(&self.reading);
        loop {
            if reading.stop.is_some_and(|stop| reading.position >= stop) {
                self.finish(&mut reading);
                return Err(Stopped::End);
            }
            if reading.fetch.is_none() {
                let uri = lock(&self.uri).clone();
                let uri = uri.ok_or(Stopped::Failed(Failure::Connection))?;
                let agent = lock(&self.idle).take().unwrap_or_else(agent);
                let (wake, fetch) = Fetch::start(agent, uri, reading.position, reading.stop);
                lock(&self.cancel).wake = Some(wake);
                reading.fetch = Some(fetch);
            }
            if lock(&self.cancel).flushing {
                return Err(Stopped::Flushing);
            }
            let message = reading.fetch.as_ref().and_then(|f| f.messages.recv().ok());
            let failure = match message {
                Some(Message::Wake) => continue,
                Some(Message::Head(head)) => {
                    // A later range answers for the same file, or for a live stream none.
                    lock(&self.head).get_or_insert(head);
                    continue;
                }
                Some(Message::Block(mut block)) => {
                    if let Some(stop) = reading.stop {
                        let left = usize::try_from(stop - reading.position);
                        block.truncate(left.unwrap_or(usize::MAX));
                    }
                    let offset = reading.position;
                    reading.position += block.len() as u64;
                    reading.failures = 0;
                    return Ok((offset, block));
                }
                Some(Message::End) if self.size().is_none_or(|s| reading.position >= s) => {
                    self.finish(&mut reading);
                    return Err(Stopped::End);
                }
                Some(Message::Failed(failure)) => failure,
                // The server hung up early.
                Some(Message::End) | None => Failure::Connection,
            };
            self.finish(&mut reading);
            let is_away = matches!(failure, Failure::Connection | Failure::Status(500..));
            if is_away && lock(&self.reserve).lasts() {
                self.rest(ASKS_AGAIN);
                continue;
            }
            match failure {
                Failure::PastEnd => return Err(Stopped::End),
                Failure::Connection if reading.failures < RETRIES => reading.failures += 1,
                failure => return Err(Stopped::Failed(failure)),
            }
        }
    }
    /// Waits, or until somebody else needs the source.
    fn rest(&self, pause: Duration) {
        let (wake, waiting) = mpsc::sync_channel(1);
        {
            let mut cancel = lock(&self.cancel);
            if cancel.flushing {
                return;
            }
            cancel.wake = Some(wake);
        }
        // Woken or not, whoever waits looks at the source again.
        let _ = waiting.recv_timeout(pause);
    }
    /// Lets go of a request that has nothing more to send, and keeps its connection.
    fn finish(&self, reading: &mut Reading) {
        if let Some(mut fetch) = reading.fetch.take() {
            fetch.over = true;
            *lock(&self.idle) = Some(fetch.agent.clone());
        }
    }
}

impl Stopped {
    /// Ends the stream of `source`, with an error on its bus if there is something to tell. Never
    /// names the address, which may be signed.
    pub fn report(self, source: &impl IsA<gst::Element>) -> gst::FlowError {
        let failure = match self {
            Self::Flushing => return gst::FlowError::Flushing,
            Self::End => return gst::FlowError::Eos,
            Self::Unreadable => {
                gst::element_error!(
                    source,
                    gst::StreamError::WrongType,
                    ["The recording has no clock"]
                );
                return gst::FlowError::Error;
            }
            Self::Failed(failure) => failure,
        };
        match failure {
            Failure::Status(status) => {
                let kind = match status {
                    404 => gst::ResourceError::NotFound,
                    401..=403 | 407 => gst::ResourceError::NotAuthorized,
                    _ => gst::ResourceError::OpenRead,
                };
                // The HLS demuxer reads the status to tell a late segment from a lost one.
                gst::element_error!(
                    source,
                    kind,
                    ["The server answered with status {status}"],
                    details: gst::Structure::builder("details")
                        .field("http-status-code", u32::from(status))
                        .build()
                );
            }
            Failure::NoRanges | Failure::PastEnd => gst::element_error!(
                source,
                gst::ResourceError::Seek,
                ["The server cannot continue from the middle of this stream"]
            ),
            Failure::Connection => gst::element_error!(
                source,
                gst::ResourceError::Read,
                ["The connection failed {} times in a row", RETRIES + 1]
            ),
        }
        gst::FlowError::Error
    }
}

/// Neither source can be read at random, and both should be buffered.
pub(crate) fn describe(query: &mut gst::query::Scheduling) {
    let flags = gst::SchedulingFlags::SEQUENTIAL | gst::SchedulingFlags::BANDWIDTH_LIMITED;
    query.set(flags, 1, -1, 0);
    query.add_scheduling_modes([gst::PadMode::Push]);
}

pub(crate) fn pad_templates() -> &'static [gst::PadTemplate] {
    static TEMPLATES: LazyLock<Vec<gst::PadTemplate>> = LazyLock::new(|| {
        gst::PadTemplate::new(
            "src",
            gst::PadDirection::Src,
            gst::PadPresence::Always,
            &gst::Caps::new_any(),
        )
        .into_iter()
        .collect()
    });
    &TEMPLATES
}

mod imp {
    use super::*;

    #[derive(Default)]
    pub struct HttpSource {
        pub(super) reader: Reader,
        /// The address as it was given, which may name another piece to read instead.
        given: Mutex<Option<String>>,
        pub(super) start: Mutex<Option<HeadStart>>,
        /// Whether the segment knows the length.
        told: AtomicBool,
    }

    #[glib::object_subclass]
    impl ObjectSubclass for HttpSource {
        const NAME: &'static str = "MpxHttpSource";
        type Type = super::HttpSource;
        type ParentType = gst_base::PushSrc;
        type Interfaces = (gst::URIHandler,);
    }

    impl ObjectImpl for HttpSource {
        fn constructed(&self) {
            self.parent_constructed();
            self.obj().set_automatic_eos(false);
            self.obj().set_format(gst::Format::Bytes);
        }
    }

    impl GstObjectImpl for HttpSource {}

    impl ElementImpl for HttpSource {
        fn metadata() -> Option<&'static gst::subclass::ElementMetadata> {
            static METADATA: LazyLock<gst::subclass::ElementMetadata> = LazyLock::new(|| {
                gst::subclass::ElementMetadata::new(
                    "HTTP source",
                    "Source/Network",
                    "Reads media over HTTP and HTTPS",
                    "Multiplex",
                )
            });
            Some(&METADATA)
        }

        fn pad_templates() -> &'static [gst::PadTemplate] {
            pad_templates()
        }
    }

    impl URIHandlerImpl for HttpSource {
        const URI_TYPE: gst::URIType = gst::URIType::Src;

        fn protocols() -> &'static [&'static str] {
            &["http", "https"]
        }

        fn uri(&self) -> Option<String> {
            lock(&self.reader.uri).clone()
        }

        fn set_uri(&self, uri: &str) -> Result<(), glib::Error> {
            if self.obj().current_state() > gst::State::Ready {
                let message = "The address cannot change while it is being read";
                return Err(glib::Error::new(gst::URIError::BadState, message));
            }
            *lock(&self.given) = Some(uri.to_owned());
            *lock(&self.reader.uri) = Some(head_start::resolve(uri, None));
            Ok(())
        }
    }

    impl BaseSrcImpl for HttpSource {
        // The first request waits for `create`, so starting never waits for the network.
        fn start(&self) -> Result<(), gst::ErrorMessage> {
            self.told.store(false, Ordering::Relaxed);
            self.reader.reset();
            let start = lock(&self.start);
            let given = lock(&self.given);
            *lock(&self.reader.uri) = given
                .as_ref()
                .map(|given| head_start::resolve(given, start.as_ref()));
            Ok(())
        }

        fn stop(&self) -> Result<(), gst::ErrorMessage> {
            self.reader.reset();
            Ok(())
        }

        fn is_seekable(&self) -> bool {
            self.reader.is_seekable()
        }

        fn size(&self) -> Option<u64> {
            self.reader.size()
        }

        fn unlock(&self) -> Result<(), gst::ErrorMessage> {
            self.reader.set_flushing(true);
            Ok(())
        }

        fn unlock_stop(&self) -> Result<(), gst::ErrorMessage> {
            self.reader.set_flushing(false);
            Ok(())
        }

        fn query(&self, query: &mut gst::QueryRef) -> bool {
            match query.view_mut() {
                gst::QueryViewMut::Scheduling(query) => {
                    describe(query);
                    true
                }
                gst::QueryViewMut::Uri(query) => {
                    let uri = lock(&self.reader.uri).clone();
                    let head = lock(&self.reader.head);
                    if let Some(head) = head.as_ref()
                        && uri.as_ref() != Some(&head.address)
                    {
                        query.set_redirection(Some(&head.address), false);
                    }
                    query.set_uri(uri.as_ref());
                    true
                }
                _ => BaseSrcImplExt::parent_query(self, query),
            }
        }

        fn do_seek(&self, segment: &mut gst::Segment) -> bool {
            let Some(segment) = segment.downcast_ref::<gst::format::Bytes>() else {
                return false;
            };
            let start = segment.start().map_or(0, |start| *start);
            self.reader.seek(start, segment.stop().map(|stop| *stop));
            true
        }
    }

    impl PushSrcImpl for HttpSource {
        fn create(&self, _: Option<&mut gst::BufferRef>) -> Result<CreateSuccess, gst::FlowError> {
            let next = self.reader.next();
            let (offset, block) = next.map_err(|stopped| stopped.report(&*self.obj()))?;
            if !self.told.swap(true, Ordering::Relaxed) {
                self.tell_length();
            }
            let mut buffer = gst::Buffer::from_mut_slice(block);
            if let Some(buffer) = buffer.get_mut() {
                buffer.set_offset(offset);
            }
            Ok(CreateSuccess::NewBuffer(buffer))
        }
    }

    impl HttpSource {
        /// Demuxers and parsers ask once, on the first bytes, how long the file is and whether it
        /// can seek. `BaseSrc` answers from its segment, and has looked at `size` for the last time
        /// before the request was made, so the segment has to learn the length before any byte.
        fn tell_length(&self) {
            let mut segment = self.obj().segment();
            if let Some(size) = self.reader.size()
                && let Some(bytes) = segment.downcast_mut::<gst::format::Bytes>()
            {
                bytes.set_duration(gst::format::Bytes::from_u64(size));
                // Only fails for a segment in another format than this one came in.
                let _ = self.obj().new_segment(&segment);
                let changed = gst::message::DurationChanged::builder().src(&*self.obj());
                let _ = self.obj().post_message(changed.build());
            }
        }
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::{
        in_window::{InWindowPlayer, LivePlayer},
        playback::PlaybackBackend,
    };
    use gstreamer_app::AppSink;
    use mpx_protocol::MediaKind;
    use std::{
        io::{BufRead, BufReader, Write},
        net::{TcpListener, TcpStream},
        time::Instant,
    };

    type TestResult = std::result::Result<(), Box<dyn std::error::Error>>;

    /// Answers every request with `answer`, given the first byte asked for if any, until the test ends.
    fn serve(
        answer: impl Fn(&mut TcpStream, Option<u64>) -> std::io::Result<()> + Send + Sync + 'static,
    ) -> std::io::Result<String> {
        let listener = TcpListener::bind("127.0.0.1:0")?;
        let address = format!("http://{}/clip?secret=token", listener.local_addr()?);
        let answer = std::sync::Arc::new(answer);
        std::thread::spawn(move || {
            for mut socket in listener.incoming().flatten() {
                let answer = answer.clone();
                std::thread::spawn(move || -> std::io::Result<()> {
                    let mut start = None;
                    for line in BufReader::new(socket.try_clone()?).lines() {
                        let line = line?.to_lowercase();
                        if line.is_empty() {
                            break;
                        }
                        if let Some(range) = line.strip_prefix("range: bytes=") {
                            start = range.split('-').next().and_then(|v| v.parse().ok());
                        }
                    }
                    answer(&mut socket, start)
                });
            }
        });
        Ok(address)
    }

    /// A file that is served from any byte, by a server that hangs up after `limit` bytes.
    pub fn file(data: Vec<u8>, limit: usize) -> std::io::Result<String> {
        labelled_file(data, limit, ["", ""])
    }

    /// As `file`, with these header lines for all of it, and those for the rest of it. A Plex server
    /// sends the rest of whatever file is there now, and only the headers tell.
    pub fn labelled_file(
        data: Vec<u8>,
        limit: usize,
        [whole, rest_of_it]: [&'static str; 2],
    ) -> std::io::Result<String> {
        serve(move |socket, start| {
            let size = data.len();
            let from = start.unwrap_or(0) as usize;
            let rest = data.get(from..).unwrap_or_default();
            let labels = start.map_or(whole, |_| rest_of_it);
            let status = match start {
                Some(_) => format!(
                    "206 Partial Content\r\nContent-Range: bytes {from}-{}/{size}",
                    size - 1
                ),
                None => "200 OK\r\nAccept-Ranges: bytes".to_owned(),
            };
            write!(
                socket,
                "HTTP/1.1 {status}\r\n{labels}Connection: close\r\nContent-Length: {}\r\n\r\n",
                rest.len(),
            )?;
            socket.write_all(&rest[..rest.len().min(limit)])
        })
    }

    fn bytes() -> Vec<u8> {
        (0..1_000_000_u32).map(|i| (i / 7) as u8).collect()
    }

    struct Pipe {
        pipeline: gst::Pipeline,
        sink: AppSink,
    }

    impl Drop for Pipe {
        fn drop(&mut self) {
            let _ = self.pipeline.set_state(gst::State::Null);
        }
    }

    impl Pipe {
        /// Lets GStreamer choose the source for `uri`, as playbin does.
        fn open(uri: &str) -> std::result::Result<Self, Box<dyn std::error::Error>> {
            gst::init()?;
            register()?;
            let source = gst::Element::make_from_uri(gst::URIType::Src, uri, None)?;
            assert!(source.is::<HttpSource>());
            let sink = AppSink::builder().sync(false).build();
            let pipeline = gst::Pipeline::new();
            pipeline.add_many([&source, sink.upcast_ref()])?;
            source.link(&sink)?;
            Ok(Self { pipeline, sink })
        }
        fn read_to_end(&self) -> Vec<u8> {
            let mut data = Vec::new();
            while let Ok(sample) = self.sink.pull_sample() {
                if let Some(map) = sample.buffer().and_then(|b| b.map_readable().ok()) {
                    data.extend_from_slice(&map);
                }
            }
            data
        }
    }

    #[test]
    fn a_dropped_connection_continues_where_it_stopped() -> TestResult {
        let reader = Pipe::open(&file(bytes(), 90_000)?)?;
        reader.pipeline.set_state(gst::State::Playing)?;
        assert!(reader.read_to_end() == bytes());
        Ok(())
    }

    /// As when the server hears that the title before it stopped just as this one is asked for.
    #[test]
    fn a_file_cut_before_it_begins_is_asked_for_again() -> TestResult {
        for sent in ["", "HTTP/1.1 200 OK\r\nContent-Le"] {
            let is_cut = AtomicBool::new(false);
            let reader = Pipe::open(&serve(move |socket, start| {
                if !is_cut.swap(true, Ordering::Relaxed) {
                    return socket.write_all(sent.as_bytes());
                }
                assert_eq!(start, None);
                let size = bytes().len();
                write!(socket, "HTTP/1.1 200 OK\r\nContent-Length: {size}\r\n\r\n")?;
                socket.write_all(&bytes())
            })?)?;
            reader.pipeline.set_state(gst::State::Playing)?;
            assert!(reader.read_to_end() == bytes(), "cut after {sent:?}");
        }
        Ok(())
    }

    #[test]
    fn a_seek_reads_only_the_range_it_names() -> TestResult {
        let reader = Pipe::open(&file(bytes(), usize::MAX)?)?;
        reader.pipeline.set_state(gst::State::Paused)?;
        reader.pipeline.state(gst::ClockTime::from_seconds(5)).0?;
        reader.pipeline.seek(
            1.,
            gst::SeekFlags::FLUSH,
            gst::SeekType::Set,
            gst::format::Bytes::from_u64(400_001),
            gst::SeekType::Set,
            gst::format::Bytes::from_u64(700_003),
        )?;
        reader.pipeline.set_state(gst::State::Playing)?;
        assert!(reader.read_to_end() == bytes()[400_001..700_003]);
        Ok(())
    }

    /// Demuxers and parsers ask only once, on the first bytes, whether they can seek.
    #[test]
    fn every_kind_of_file_seeks() -> TestResult {
        let dir = tempfile::tempdir()?;
        let audio = ["-f", "lavfi", "-i", "sine=frequency=440"];
        let video = ["-f", "lavfi", "-i", "testsrc2=size=320x240:rate=24"];
        let encoded = ["-c:v", "libx264", "-g", "24", "-c:a", "aac"];
        for (name, inputs, codecs) in [
            ("film.mkv", [&video[..], &audio], &encoded[..]),
            // ffmpeg writes the index of an MP4 at the end unless told otherwise.
            ("film.mp4", [&video, &audio], &encoded),
            ("film.ts", [&video, &audio], &encoded),
            ("song.mp3", [&audio, &[]], &["-c:a", "libmp3lame"]),
            ("song.m4a", [&audio, &[]], &["-c:a", "aac"]),
        ] {
            let path = dir.path().join(name);
            assert!(
                std::process::Command::new("ffmpeg")
                    .args(["-loglevel", "error"])
                    .args(inputs.concat())
                    .args(codecs)
                    .args(["-t", "20"])
                    .arg(&path)
                    .status()?
                    .success()
            );
            seeks(name, &file(std::fs::read(path)?, usize::MAX)?)
                .map_err(|error| format!("{name}: {error}"))?;
        }
        Ok(())
    }

    fn seeks(name: &str, uri: &str) -> TestResult {
        let kind = if name.starts_with("song") {
            MediaKind::Music
        } else {
            MediaKind::Movie
        };
        let mut player = InWindowPlayer::new(rune::NativeSurface::new())?;
        let sink = gst::ElementFactory::make("fakesink")
            .property("sync", true)
            .build()?;
        let playbin = player.playbin();
        playbin.set_property("audio-sink", &sink);
        player.load(uri, kind, 0)?;
        let wait = |player: &mut InWindowPlayer, done: &dyn Fn(&InWindowPlayer) -> bool| {
            let start = Instant::now();
            while !done(player) {
                if start.elapsed() > Duration::from_secs(10) {
                    return Err(format!("stuck: {:?}", player.telemetry()));
                }
                player.tick(0).map_err(|error| error.to_string())?;
                std::thread::sleep(Duration::from_millis(2));
            }
            Ok(())
        };
        // A TS or MP3 file does not say how long it is, so its length is an estimate that comes late.
        wait(&mut player, &|p| p.ready() && p.telemetry().duration_ms > 0)?;
        let long = 18_000..23_000;
        assert!(long.contains(&player.telemetry().duration_ms), "{name}");
        let mut query = gst::query::Seeking::new(gst::Format::Time);
        assert!(playbin.query(&mut query), "{name}");
        let (seekable, _, _) = query.result();
        assert!(seekable, "{name}");
        // GStreamer's TS demuxer loses its place on many seeks over HTTP, whatever the source.
        let once = if name.ends_with(".ts") { 1 } else { usize::MAX };
        for target in [3000, 15_000, 500, 18_000, 9000].into_iter().take(once) {
            player
                .seek_ms(target)
                .map_err(|error| format!("seek to {target}: {error}"))?;
            wait(&mut player, &|p| p.telemetry().position_ms > target)?;
            let landed = player.telemetry().position_ms;
            assert!(
                landed < target + 1500,
                "{name}: {target} landed at {landed}"
            );
        }
        Ok(())
    }

    #[test]
    fn a_redirect_is_followed_and_reported() -> TestResult {
        let target = file(bytes(), usize::MAX)?;
        let to = target.clone();
        let reader = Pipe::open(&serve(move |socket, _| {
            write!(
                socket,
                "HTTP/1.1 302 Found\r\nLocation: {to}\r\nContent-Length: 0\r\n\r\n"
            )
        })?)?;
        reader.pipeline.set_state(gst::State::Paused)?;
        reader.pipeline.state(gst::ClockTime::from_seconds(5)).0?;
        let mut query = gst::query::Uri::new();
        assert!(reader.sink.query(&mut query));
        assert_eq!(query.uri_redirection().as_deref(), Some(target.as_str()));
        reader.pipeline.set_state(gst::State::Playing)?;
        assert!(reader.read_to_end() == bytes());
        Ok(())
    }

    #[test]
    fn closing_never_waits_for_a_silent_server_and_hangs_up_on_it() -> TestResult {
        for headers in [
            "",
            "HTTP/1.1 200 OK\r\nAccept-Ranges: bytes\r\nContent-Length: 9\r\n\r\n",
        ] {
            let (tx, hung_up) = mpsc::channel();
            let (connected, connection) = mpsc::channel();
            let reader = Pipe::open(&serve(move |socket, _| {
                socket.write_all(headers.as_bytes())?;
                let _ = connected.send(());
                // Returns once the other side closes the connection.
                let _ = socket.read(&mut [0]);
                let _ = tx.send(());
                Ok(())
            })?)?;
            reader.pipeline.set_state(gst::State::Playing)?;
            connection.recv_timeout(Duration::from_secs(60))?;
            assert!(hung_up.try_recv().is_err());
            // Well before the reader would give up on a silent server by itself.
            let promptly = SILENCE / 3;
            let start = Instant::now();
            reader.pipeline.set_state(gst::State::Null)?;
            assert!(start.elapsed() < promptly);
            hung_up.recv_timeout(promptly)?;
        }
        Ok(())
    }

    #[test]
    fn a_refusal_names_its_status_and_not_the_address() -> TestResult {
        let reader = Pipe::open(&serve(|socket, _| {
            socket.write_all(b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n")
        })?)?;
        reader.pipeline.set_state(gst::State::Playing)?;
        let bus = reader.pipeline.bus().ok_or("bus")?;
        let message = bus
            .timed_pop_filtered(gst::ClockTime::from_seconds(5), &[gst::MessageType::Error])
            .ok_or("no error")?;
        let gst::MessageView::Error(error) = message.view() else {
            return Err("not an error".into());
        };
        assert!(error.error().matches(gst::ResourceError::NotFound));
        let status = error
            .details()
            .and_then(|d| d.get::<u32>("http-status-code").ok());
        assert_eq!(status, Some(404));
        assert!(!format!("{error:?}").contains("secret"));
        Ok(())
    }
}
