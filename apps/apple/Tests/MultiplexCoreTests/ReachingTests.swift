import Foundation
import Synchronization
import Testing
@testable import MultiplexCore

/// Time that only moves when the test says so.
@MainActor
private final class ManualTimer {
    private(set) var now = Date(timeIntervalSince1970: 0)
    private var waits: [Int: (at: Date, action: @MainActor () -> Void)] = [:]
    private var last = 0

    func timer<Value>() -> Reconnect<Value>.Timer {
        .init(now: { self.now }) { seconds, action in
            self.last += 1
            let id = self.last
            self.waits[id] = (self.now.addingTimeInterval(seconds), action)
            return { self.waits[id] = nil }
        }
    }

    func advance(_ seconds: TimeInterval) {
        now += seconds
        while let (id, wait) = waits.filter({ $0.value.at <= now }).min(by: { $0.value.at < $1.value.at }) {
            waits[id] = nil
            wait.action()
        }
    }
}

/// Tries answered by hand.
@MainActor
private final class Tries {
    let clock = ManualTimer()
    private(set) var state = Reaching(server: "Haus", user: "Augie")
    private(set) var ends: [String] = []
    private var answers: [CheckedContinuation<Attempt<String>, Never>] = []
    private var link: Reconnect<String>?
    /// The last try that began.
    private var begun: Task<Void, Never>?
    /// Answers given that have not reached their try.
    private var underway = 0
    var count: Int { answers.count }
    var status: String { state.status(at: clock.now) }

    init() async {
        link = Reconnect(
            state,
            timer: clock.timer(),
            attempt: { _ in
                self.begun = self.link?.running
                let outcome = await withCheckedContinuation { self.answers.append($0) }
                self.underway -= 1
                return outcome
            },
            onChange: { self.state = $0 },
            onOpened: { self.ends.append("opened \($0)") },
            onRefused: { self.ends.append("refused") }
        )
        link?.start()
        await settle()
    }

    /// Lets everything that can run now do so, however long a busy computer takes over it.
    func settle() async {
        while underway > 0 || (link?.running != nil && link?.running != begun) { await Task.yield() }
    }

    func answer(_ outcome: Attempt<String>, to index: Int? = nil) async {
        underway += 1
        answers[index ?? answers.count - 1].resume(returning: outcome)
        await settle()
    }

    func advance(_ seconds: TimeInterval) async {
        clock.advance(seconds)
        await settle()
    }

    func again(restart: Bool = false) async {
        link?.again(restart: restart)
        await settle()
    }

    func progressed() { link?.progressed() }

    func hold(_ on: Bool) async {
        link?.hold(on)
        await settle()
    }

    /// Answers what is left, which a continuation has to be.
    func end(from index: Int) {
        link?.stop()
        underway += answers[index...].count
        for answer in answers[index...] { answer.resume(returning: .refused) }
    }
}

@Suite("Waiting for a server that does not answer", .timeLimit(.minutes(1)))
@MainActor
struct ReconnectTests {
    private let off = Attempt<String>.failed(Unreached(.server))

    @Test func triesAreFurtherApartEachTimeUpToHalfAMinute() async {
        let tries = await Tries()
        for wait in [3, 6, 12, 24, 30, 30] as [TimeInterval] {
            await tries.answer(off)
            #expect(tries.status == "Trying again in \(Int(wait)) s")
            let before = tries.count
            await tries.advance(wait - 0.5)
            #expect(tries.count == before)
            await tries.advance(0.5)
            #expect(tries.count == before + 1 && tries.status == "Trying again")
        }
        await tries.answer(.opened("Haus"))
        #expect(tries.ends == ["opened Haus"])
        await tries.advance(600)
        #expect(tries.count == 7 && !tries.state.slow)
    }

    @Test func partOfAnAnswerIsNoSilence() async {
        let tries = await Tries()
        await tries.advance(5)
        tries.progressed()
        await tries.advance(5)
        #expect(!tries.state.slow)
        await tries.advance(1)
        #expect(tries.state.slow)
        tries.end(from: 0)
    }

    @Test func aFirstTryWithoutAnAnswerIsCalledSlowAfterSixSeconds() async {
        let tries = await Tries()
        await tries.advance(5.9)
        #expect(!tries.state.hasCard)
        await tries.advance(0.1)
        #expect(tries.state.title == "Waiting for Haus" && tries.status == "Still trying" && tries.count == 1)
        await tries.answer(.opened("Haus"))
        #expect(tries.ends == ["opened Haus"])
    }

    @Test func aRefusedSignInEndsIt() async {
        let tries = await Tries()
        await tries.answer(.refused)
        await tries.advance(600)
        #expect(tries.ends == ["refused"] && tries.count == 1)
    }

    @Test func tryAgainSkipsTheWaitAndANetworkThatIsBackAlsoTheTryFromBeforeIt() async {
        let tries = await Tries()
        await tries.again()
        #expect(tries.count == 1, "one is under way")
        await tries.again(restart: true)
        #expect(tries.count == 2)
        await tries.answer(.opened("too late"), to: 0)
        #expect(tries.ends.isEmpty)
        await tries.answer(off)
        await tries.again()
        #expect(tries.count == 3)
        await tries.advance(600)
        #expect(tries.count == 3, "the wait it skipped starts nothing")
        tries.end(from: 2)
    }

    @Test func askingAgainDoesNotMakeTheNextWaitLonger() async {
        let tries = await Tries()
        await tries.answer(off)
        #expect(tries.status == "Trying again in 3 s")
        for _ in 0..<5 {
            await tries.again()
            await tries.answer(off)
            #expect(tries.status == "Trying again in 3 s")
        }
        await tries.advance(3)
        await tries.answer(off)
        #expect(tries.status == "Trying again in 6 s")
    }

    @Test func nothingMovesUnderAViewerWhoIsBusy() async {
        let tries = await Tries()
        await tries.answer(off)
        await tries.hold(true)
        await tries.advance(600)
        await tries.again(restart: true)
        #expect(tries.count == 1)
        await tries.hold(false)
        #expect(tries.count == 2)
        await tries.hold(true)
        await tries.answer(.opened("Haus"))
        await tries.again()
        #expect(tries.ends.isEmpty && tries.count == 2)
        await tries.hold(false)
        #expect(tries.ends == ["opened Haus"])
    }

    @Test func aSlowServerGetsLongerEachTime() {
        #expect([0, 1, 2, 3, 50].map(ReconnectTiming.identityTimeout) == [4, 8, 16, 20, 20].map { .seconds($0) })
    }
}

/// A server that answers as the test says, and what the app hears of it.
@MainActor
private final class Watched {
    let clock = ManualTimer()
    var why: ReachWhy? = .server
    private(set) var asked = 0
    private(set) var heard: [String] = []
    let watch: ServerWatch
    let pulse: ServerPulse
    let http: Answering

    init(patience: Duration = .seconds(4)) {
        let http = Answering()
        self.http = http
        pulse = ServerPulse(http, patience: patience)
        weak var me: Watched?
        watch = ServerWatch(pulse: pulse, timer: clock.timer()) { _, _ in
            me?.asked += 1
            return me?.why
        }
        me = self
        watch.onAway = { me?.heard.append("away") }
        watch.onAnswer = { me?.heard.append($0 ? "back" : "there all along") }
        watch.follow(Fixtures.server, user: "Augie")
    }

    /// Lets a try begin and end.
    func settle() async { for _ in 0..<200 { await Task.yield() } }

    func ask(_ path: String = "/hubs", of server: VerifiedServer = Fixtures.server) async -> Int? {
        do throws(PlexError) {
            return try await pulse.send(HTTPRequest(url: server.uri.appending(path: path)), operation: "Ask").status
        } catch { return nil }
    }
}

/// Answers every request with one status, or with nothing.
private final class Answering: HTTPTransport {
    let status = Mutex<Int?>(200)
    let count = Mutex(0)

    func send(_ request: HTTPRequest, operation: String) async throws(PlexError) -> HTTPResponse {
        count.withLock { $0 += 1 }
        guard let status = status.withLock({ $0 }) else { throw .transport(operation: operation, url: request.url.absoluteString, reason: "refused") }
        return HTTPResponse(status: status, body: Data())
    }
}

@Suite("Noticing that the server is gone or back", .timeLimit(.minutes(1)))
@MainActor
struct ServerWatchTests {
    /// A film that runs again tells it sooner than the next try, which can be half a minute away.
    @Test func whateverHeardFromTheServerEndsTheAsking() async {
        let app = Watched()
        app.watch.heardFromServer()
        #expect(app.heard.isEmpty, "it was not in doubt")
        app.watch.doubt()
        await app.settle()
        #expect(app.heard == ["away"] && app.watch.away != nil)
        app.watch.heardFromServer()
        #expect(app.heard == ["away", "back"] && app.watch.away == nil && !app.watch.isDoubted)
        app.clock.advance(600)
        await app.settle()
        #expect(app.asked == 1)
        #expect(await app.ask() == 200)
    }

    @Test func aHealthyServerIsNeverAskedAndOneLostRequestIsNotTold() async {
        let app = Watched()
        app.why = nil
        #expect(await app.ask() == 200)
        #expect(await app.ask("/missing") == 200)
        app.clock.advance(600)
        await app.settle()
        #expect(app.asked == 0)
        app.http.status.withLock { $0 = nil }
        #expect(await app.ask() == nil)
        await app.settle()
        #expect(app.asked == 1 && app.watch.away == nil && app.heard == ["there all along"])
        app.clock.advance(600)
        await app.settle()
        #expect(app.asked == 1)
    }

    @Test func aServerThatIsGoneIsToldOnceAndAskedUntilItIsBack() async {
        let app = Watched()
        app.http.status.withLock { $0 = 503 }
        app.why = .serverError
        #expect(await app.ask() == 503)
        await app.settle()
        #expect(app.watch.away?.title == "Cannot reach \(Fixtures.server.name)" && app.heard == ["away"])
        let sent = app.http.count.withLock { $0 }
        // Nothing waits for a server that is known to be away, and no page that asks makes it be asked sooner.
        for _ in 0..<200 {
            #expect(await app.ask() == nil)
            app.watch.doubt()
        }
        await app.settle()
        #expect(app.http.count.withLock { $0 } == sent && app.asked == 1)
        // A minute of that: after 3, 9, 21, 45 seconds.
        for _ in 0..<60 {
            app.clock.advance(1)
            _ = await app.ask()
            await app.settle()
        }
        #expect(app.asked == 5)
        app.watch.viewerAsks()
        await app.settle()
        #expect(app.asked == 6 && app.heard == ["away"])
        app.why = nil
        app.clock.advance(30)
        await app.settle()
        #expect(app.watch.away == nil && app.heard == ["away", "back"])
        #expect(await app.ask() == 503)
    }

    @Test func aRequestThatTakesLongIsReasonEnough() async throws {
        let app = Watched(patience: .milliseconds(10))
        let slow = ServerPulse(SilentServer(), patience: .milliseconds(10))
        let doubts = Mutex(0)
        slow.follow(Fixtures.server.uri) { doubts.withLock { $0 += 1 } }
        let request = Task { try? await slow.send(HTTPRequest(url: Fixtures.server.uri), operation: "Ask") }
        while doubts.withLock({ $0 }) == 0 { try await Task.sleep(for: .milliseconds(5)) }
        request.cancel()
        // Another server's silence says nothing about this one.
        let other = VerifiedServer(name: "Cabin", machineIdentifier: "cabin", uri: builtIn("https://cabin.abc.plex.direct"), accessToken: "t", local: true, relay: false)
        app.http.status.withLock { $0 = nil }
        #expect(await app.ask(of: other) == nil)
        await app.settle()
        #expect(app.asked == 0)
    }

    @Test func leavingTheServerEndsTheAsking() async {
        let app = Watched()
        app.watch.doubt()
        await app.settle()
        #expect(app.watch.away != nil)
        app.watch.follow(nil)
        app.clock.advance(600)
        await app.settle()
        #expect(app.watch.away == nil && app.asked == 1)
        #expect(await app.ask() == 200)
    }
}

/// Never answers.
private struct SilentServer: HTTPTransport {
    func send(_ request: HTTPRequest, operation: String) async throws(PlexError) -> HTTPResponse {
        try? await Task.sleep(for: .seconds(30))
        throw .cancelled(operation: operation)
    }
}

@Suite("What the viewer reads meanwhile")
struct ReachingTests {
    private let haus = ServerChoice(machineIdentifier: "haus", name: "Haus", reachable: false)
    private let cabin = ServerChoice(machineIdentifier: "cabin", name: "Cabin", reachable: true)

    @Test func itSaysWhatItWaitsForAndWhy() {
        var state = Reaching(server: "Haus", user: "Augie")
        #expect(state.connecting == "Connecting to Haus" && !state.hasCard)
        #expect(Reaching().connecting == "Connecting to your Plex server")
        for why in ReachWhy.allCases {
            state.failure = Unreached(why, server: cabin)
            let title = switch why {
            case .noServers: "No server to connect to"
            case .plex, .plexError: "Cannot reach plex.tv"
            default: "Cannot reach Cabin"
            }
            #expect(state.title == title)
            #expect(state.reason.hasSuffix("You are still signed in as Augie."))
        }
        state.failure = Unreached(.plex)
        #expect(state.reason == "It says where your servers are, and it does not answer. Check this device's network connection. You are still signed in as Augie.")
        state.failure = Unreached(.refused, server: haus)
        #expect(state.reason == "It refuses this sign-in. Its owner may have removed your access, or it cannot check with plex.tv right now. You are still signed in as Augie.")
    }

    @Test func aPlayerSaysTheSameAndHowItGoesOn() {
        func words(_ why: ReachWhy?, _ goingOn: PlayerWait.GoingOn) -> String { PlayerWait(server: "Haus", why: why, what: "the video", goingOn: goingOn).words }
        #expect(words(.server, .byItself) == "Cannot reach Haus. It does not answer. It may be off, or on a network this device cannot get to. "
            + "Once it is back, the video goes on by itself from the same place.")
        #expect(words(.serverError, .paused) == "Cannot reach Haus. It answers, but only with an error. It may still be starting. "
            + "Once it is back, the video can go on from the same place. It stays paused until then.")
        #expect(words(.server, .whereTheRoomIs).hasSuffix("Once it is back, the video goes on from where the room is."))
        // The server is there, and only slow.
        #expect(words(nil, .byItself) == "Waiting for Haus. It is taking a long time to answer. Once it comes, the video goes on by itself from the same place.")
    }

    @Test func theNoticeFitsThePageUnderIt() {
        var state = Reaching(server: "Haus")
        state.failure = Unreached(.serverError, server: haus)
        #expect(state.notice(lacks: false) == "It answers, but only with an error. It may still be starting. You are seeing what was here last time.")
        #expect(state.notice(lacks: true) == "It answers, but only with an error. It may still be starting. What is missing here comes as soon as it is back.")
        #expect(state.notice(lacks: true, hasNetwork: false) == "This device has no network. What is missing here comes as soon as it is back.")
    }

    @Test func onlyAnotherServerThatAnswersIsOffered() {
        #expect(Unreached(.server, server: haus, servers: [haus, cabin]).other == cabin)
        #expect(Unreached(.server, server: cabin, servers: [haus, cabin]).other == nil)
        #expect(Unreached(.plex).other == nil)
    }

    @Test func theWayToAnotherProfileIsThereWhilePlexTVAnswersAndThereIsOne() {
        let profiles = (1...2).map { HomeUser(id: $0, uuid: "\($0)", title: "Profile \($0)") }
        var state = Reaching(server: "Haus")
        #expect(state.offersProfiles(profiles), "a slow server is as good a reason")
        for why in ReachWhy.allCases {
            state.failure = Unreached(why)
            #expect(state.offersProfiles(profiles) == (why != .plex && why != .plexError))
            #expect(!state.offersProfiles(Array(profiles.prefix(1))) && !state.offersProfiles([]))
        }
    }

    @Test func anAccountWithoutAServerHasNoneToChoose() {
        var state = Reaching(server: "Haus")
        #expect(state.offersServers)
        for why in ReachWhy.allCases {
            state.failure = Unreached(why)
            #expect(state.offersServers == (why != .noServers))
        }
    }

    @Test func aRowSaysHowItsServerIs() {
        #expect(cabin.line(nil) == "Reachable" && haus.line(.opening("cabin")) == "Not reachable")
        #expect(cabin.line(.opening("cabin")) == "Connecting to Cabin")
        #expect(cabin.line(.failed("cabin")) == "That server is not reachable from here either.")
    }
}

/// plex.tv and two servers, each with a will of its own.
private final class Network: HTTPTransport {
    struct Will {
        /// What a host, or one path of it, answers instead of what it should: a status, or 0 for nothing.
        var failing: [String: Int] = [:]
        /// The access tokens plex.tv hands out, one each time it is asked; the last one stays.
        var tokens = ["access"]
        var hasServers = true
        /// The only one Haus lets in.
        var known = "access"
        /// Whether plex.tv is gone once Haus has refused.
        var plexGoes = false
    }

    let will: Mutex<Will>
    init(_ will: Will = Will()) { self.will = Mutex(will) }

    func send(_ request: HTTPRequest, operation: String) async throws(PlexError) -> HTTPResponse {
        let host = (request.url.host ?? "").split(separator: ".").first.map(String.init) ?? ""
        let path = request.url.path
        let answer = will.withLock { will -> (status: Int, body: String) in
            if let status = will.failing[host + path] ?? will.failing[host] { return (status, "") }
            switch path {
            case "/api/v2/user":
                return (200, #"{"id":1,"uuid":"u","username":"augie","title":"Augie"}"#)
            case "/api/v2/resources":
                let token = will.tokens.count > 1 ? will.tokens.removeFirst() : will.tokens[0]
                let servers = (will.hasServers ? [("Haus", true), ("Cabin", false)] : []).map { name, owned in
                    let id = name.lowercased()
                    return #"{"name":"\#(name)","product":"Plex Media Server","provides":"server","clientIdentifier":"\#(id)","owned":\#(owned),"accessToken":"\#(token)","connections":[{"protocol":"https","address":"a","port":32400,"uri":"https://\#(id).plex.direct:32400","local":true,"relay":false}]}"#
                }
                return (200, "[\(servers.joined(separator: ","))]")
            case "/identity":
                return (200, #"{"MediaContainer":{"machineIdentifier":"\#(host)"}}"#)
            default:
                if host == "haus", request.headers["X-Plex-Token"] != will.known {
                    if will.plexGoes { will.failing["plex"] = 0 }
                    return (401, "")
                }
                return (200, #"{"MediaContainer":{"Directory":[]}}"#)
            }
        }
        if answer.status == 0 { throw .transport(operation: operation, url: request.url.absoluteString, reason: "refused") }
        return HTTPResponse(status: answer.status, body: Data(answer.body.utf8))
    }
}

@Suite("Opening the account")
@MainActor
struct AccountOpenerTests {
    private func open(
        _ network: Network, preferred: String? = "haus", onFound: @MainActor (ServerSurvey) -> Void = { _ in }
    ) async -> Attempt<OpenedAccount<Int>> {
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: network)
        return await AccountOpener.open(ctx, token: "token", preferred: preferred, onFound: onFound) { _, server, _ async throws(PlexError) in
            try await LibraryClient.libraries(ctx, server).count
        }
    }

    private func opened(_ attempt: Attempt<OpenedAccount<Int>>) -> String? {
        if case let .opened(account) = attempt { account.server.name } else { nil }
    }

    private func why(_ attempt: Attempt<OpenedAccount<Int>>) -> Unreached? {
        if case let .failed(why) = attempt { why } else { nil }
    }

    private func isRefused(_ attempt: Attempt<OpenedAccount<Int>>) -> Bool {
        if case .refused = attempt { true } else { false }
    }

    private func network(failing: [String: Int]) -> Network { Network(.init(failing: failing)) }

    @Test func aServerThatIsOffIsWaitedForAndAnotherIsOnlyOffered() async {
        let network = network(failing: ["haus": 0])
        let unreached = why(await open(network))
        #expect(unreached?.why == .server && unreached?.server?.name == "Haus" && unreached?.other?.name == "Cabin")
        #expect(opened(await open(network, preferred: "cabin")) == "Cabin")
        #expect(opened(await open(network, preferred: "gone")) == "Cabin", "a server that has left the account gives way")
        network.will.withLock { $0.failing = [:] }
        #expect(opened(await open(network)) == "Haus")
    }

    @Test func itSaysWhichServersThereAreOnceTheyAreKnown() async {
        var found: [[ServerChoice]] = []
        _ = await open(network(failing: ["haus": 0])) { found.append($0.choices) }
        #expect(found.map { $0.map(\.name) } == [["Cabin", "Haus"]] && found.first?.map(\.reachable) == [true, false])
        found = []
        #expect(why(await open(Network(.init(hasServers: false))) { found.append($0.choices) })?.why == .noServers)
        #expect(why(await open(network(failing: ["plex": 0])) { found.append($0.choices) })?.why == .plex)
        #expect(found.isEmpty)
    }

    @Test func anErrorKeepsTheSignIn() async {
        for status in [403, 500, 503] {
            #expect(why(await open(network(failing: ["haus": status])))?.why == .serverError)
            #expect(why(await open(network(failing: ["haus/library/sections": status])))?.why == .serverError)
            #expect(why(await open(network(failing: ["plex": status])))?.why == .plexError)
        }
        #expect(why(await open(network(failing: ["plex": 0])))?.why == .plex)
        #expect(why(await open(network(failing: ["haus/identity": 401])))?.why == .serverError, "whatever sits at its address")
    }

    @Test func onlyPlexTVRefusesTheSignIn() async {
        for path in ["/api/v2/user", "/api/v2/resources"] {
            #expect(isRefused(await open(network(failing: ["plex\(path)": 401]))))
            #expect(isRefused(await open(network(failing: ["plex\(path)": 401, "haus/library/sections": 401]))))
        }
    }

    @Test func aRenewedAccessTokenOpensTheServerThatRefusedTheOldOne() async {
        #expect(opened(await open(Network(.init(tokens: ["old", "new"], known: "new")))) == "Haus")
    }

    @Test func aServerThatGoesOnRefusingKeepsTheSignIn() async {
        let unreached = why(await open(Network(.init(known: "none of these"))))
        #expect(unreached?.why == .refused && unreached?.server?.name == "Haus" && unreached?.other?.name == "Cabin")
    }

    @Test func aRefusalWhilePlexTVDoesNotAnswerIsPlexTVsToExplain() async {
        #expect(why(await open(Network(.init(known: "none of these", plexGoes: true))))?.why == .plex)
    }

    @Test func withEveryServerOffTheFirstIsWaitedFor() async {
        let unreached = why(await open(network(failing: ["haus": 0, "cabin": 0]), preferred: nil))
        #expect(unreached?.server?.name == "Haus" && unreached?.other == nil && unreached?.servers.count == 2)
    }
}
