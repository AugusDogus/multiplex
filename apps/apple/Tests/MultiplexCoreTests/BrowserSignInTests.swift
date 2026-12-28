import Foundation
import Testing
@testable import MultiplexCore

/// A plex.tv that makes PINs and links them when told.
private actor FakePlex: HTTPTransport {
    enum Answer { case pending, linked, forgotten, down }

    private(set) var created = 0
    private(set) var checks = 0
    private(set) var urls: [String] = []
    private var answer = Answer.pending

    func answer(_ answer: Answer) { self.answer = answer }

    func send(_ request: HTTPRequest, operation: String) async throws(PlexError) -> HTTPResponse {
        urls.append(request.url.absoluteString)
        guard request.method == .get else {
            created += 1
            return Self.pin(created, token: nil)
        }
        checks += 1
        switch answer {
        case .pending: return Self.pin(Int(request.url.lastPathComponent) ?? 0, token: nil)
        case .linked: return Self.pin(Int(request.url.lastPathComponent) ?? 0, token: "token-\(request.url.lastPathComponent)")
        case .forgotten: return HTTPResponse(status: 404, body: Data())
        case .down: throw .transport(operation: operation, url: request.url.absoluteString, reason: "connection lost")
        }
    }

    private static func pin(_ id: Int, token: String?) -> HTTPResponse {
        let token = token.map { "\"\($0)\"" } ?? "null"
        return HTTPResponse(status: 200, body: Data(#"{"id":\#(id),"code":"code-\#(id)","authToken":\#(token),"expiresAt":"2000-01-01T00:30:00Z"}"#.utf8))
    }
}

/// Signing in on Plex's own page, from the button to the token.
@Suite("Browser sign-in")
@MainActor
struct BrowserSignInTests {
    /// What the app sees and keeps.
    @MainActor private final class Desk {
        var events: [BrowserSignIn.Event] = []
        var saved: Pin?
        var now = made
        var clockReads = 0
    }

    /// PINs are made at `made` and expire half an hour later.
    nonisolated private static let made = Date(timeIntervalSince1970: 946_684_800)
    private let plex = FakePlex()
    private let desk = Desk()

    /// By default it polls only when it is told to check.
    private func signIn(every interval: Duration = .seconds(3600)) -> BrowserSignIn {
        let desk = desk
        return BrowserSignIn(
            PlexContext(endpoints: .live, identity: Fixtures.identity, transport: plex),
            saved: .init(load: { desk.saved }, save: { desk.saved = $0 }),
            interval: interval,
            now: {
                desk.clockReads += 1
                return desk.now
            },
            onEvent: { desk.events.append($0) }
        )
    }

    private func page(_ id: Int) throws -> URL {
        try #require(URL(string: "https://app.plex.tv/auth#?clientID=test-client&code=code-\(id)&context%5Bdevice%5D%5Bproduct%5D=Multiplex"))
    }

    private func until(_ what: Comment, _ reached: () async -> Bool) async throws {
        for _ in 0 ..< 5000 {
            if await reached() { return }
            try await Task.sleep(for: .milliseconds(1))
        }
        Issue.record(what)
    }

    private func settle() async throws { try await Task.sleep(for: .milliseconds(50)) }

    private func prepared(_ signIn: BrowserSignIn) async throws {
        signIn.prepare()
        // It notes when the PIN arrived, and then when to replace it.
        try await until("a PIN is ready") { desk.clockReads == 2 }
    }

    @Test func addressCarriesTheAppAndTheCodeAndNoReturnAddress() throws {
        let ctx = PlexContext(endpoints: .live, identity: Fixtures.identity, transport: plex)
        let pin = Pin(id: 1, code: "a/b c", authToken: nil, expiresAt: nil)
        #expect(PlexAuth.signInPage(ctx, pin)?.absoluteString == "https://app.plex.tv/auth#?clientID=test-client&code=a%2Fb%20c&context%5Bdevice%5D%5Bproduct%5D=Multiplex")
        let emulator = PlexContext(endpoints: try .emulator(origin: #require(URL(string: "http://127.0.0.1:8787"))), identity: Fixtures.identity, transport: plex)
        #expect(PlexAuth.signInPage(emulator, pin) == nil)
    }

    @Test func buttonOpensThePageAtOnceWithThePINMadeBefore() async throws {
        let signIn = signIn()
        try await prepared(signIn)
        #expect(desk.events.isEmpty)
        signIn.start()
        #expect(desk.events == [.waiting(page: try page(1), opens: true)])
        #expect(desk.saved?.code == "code-1")
        #expect(await plex.urls.first == "https://clients.plex.tv/api/v2/pins?strong=true")
        signIn.stop()
    }

    @Test func pressBeforeThePINArrivesWaitsForThatOne() async throws {
        let signIn = signIn()
        signIn.prepare()
        signIn.start()
        #expect(desk.events == [.requesting])
        let page = try page(1)
        try await until("the page opened") { desk.events.last == .waiting(page: page, opens: true) }
        #expect(await plex.created == 1)
        signIn.stop()
    }

    @Test func pinThatGrewOldUnseenIsReplacedWithoutAWord() async throws {
        let signIn = signIn()
        try await prepared(signIn)
        desk.now += BrowserSignIn.freshFor
        signIn.start()
        let page = try page(2)
        try await until("the page opened") { desk.events == [.requesting, .waiting(page: page, opens: true)] }
        signIn.stop()
    }

    @Test func pollingWithTheCodeSignsInWhenNothingComesBack() async throws {
        let signIn = signIn(every: .milliseconds(2))
        signIn.start()
        try await until("still waiting") { await plex.checks > 1 }
        await plex.answer(.down)
        let before = await plex.checks
        try await until("still waiting while offline") { await plex.checks > before + 1 }
        await plex.answer(.linked)
        try await until("signed in") { desk.events.last == .signedIn(token: "token-1") }
        #expect(desk.saved == nil)
        #expect(await plex.urls.last == "https://clients.plex.tv/api/v2/pins/1?code=code-1")
    }

    @Test func comingBackChecksAtOnceAndAnUnfinishedSignInGoesOnWaiting() async throws {
        let signIn = signIn()
        signIn.start()
        try await until("the first check") { await plex.checks == 1 }
        signIn.check()
        try await until("checked again") { await plex.checks == 2 }
        try await settle()
        #expect(desk.events.last == .waiting(page: try page(1), opens: true))
        await plex.answer(.linked)
        signIn.check()
        try await until("signed in") { desk.events.last == .signedIn(token: "token-1") }
    }

    @Test func comingBackDoesNothingWithoutASignInUnderWay() async throws {
        let signIn = signIn()
        try await prepared(signIn)
        await plex.answer(.linked)
        signIn.check()
        signIn.pageClosed()
        try await settle()
        #expect(await plex.checks == 0)
        #expect(desk.events.isEmpty)
    }

    @Test func closingThePageAsksForASignInAgainWithTheSamePage() async throws {
        let signIn = signIn()
        signIn.start()
        try await until("the first check") { await plex.checks == 1 }
        signIn.pageClosed()
        try await until("closed") { desk.events.last == .closed }
        #expect(desk.saved == nil)
        signIn.start()
        #expect(desk.events.last == .waiting(page: try page(1), opens: true))
        #expect(await plex.created == 1)
        signIn.stop()
    }

    @Test func closingThePageAfterSigningInSignsIn() async throws {
        let signIn = signIn()
        signIn.start()
        try await until("the first check") { await plex.checks == 1 }
        await plex.answer(.linked)
        signIn.pageClosed()
        try await until("signed in") { desk.events.last == .signedIn(token: "token-1") }
        #expect(!desk.events.contains(.closed))
    }

    @Test func signInGoesOnAfterTheAppWasStoppedWithoutOpeningThePage() async throws {
        desk.saved = Pin(id: 9, code: "code-9", authToken: nil, expiresAt: "2000-01-01T00:30:00Z")
        await plex.answer(.linked)
        let signIn = signIn()
        #expect(signIn.resume())
        #expect(desk.events == [.waiting(page: try page(9), opens: false)])
        try await until("signed in") { desk.events.last == .signedIn(token: "token-9") }
        #expect(desk.saved == nil)
    }

    @Test func pinThatExpiredWhileTheAppWasStoppedIsDropped() {
        desk.saved = Pin(id: 9, code: "code-9", authToken: nil, expiresAt: "2000-01-01T00:30:00Z")
        desk.now += 30 * 60
        #expect(!signIn().resume())
        #expect(desk.saved == nil)
        #expect(desk.events.isEmpty)
    }

    @Test(arguments: [true, false]) func pinThatExpiresWhileWaitingSaysSo(plexSaysSo: Bool) async throws {
        let signIn = signIn(every: .milliseconds(2))
        signIn.start()
        try await until("waiting") { await plex.checks > 0 }
        await plex.answer(plexSaysSo ? .forgotten : .down)
        if !plexSaysSo { desk.now += 30 * 60 }
        try await until("ended") { desk.events.last == .failed(.signInExpired) }
        #expect(desk.saved == nil)
        #expect(PlexError.signInExpired.userFacingMessage == "The Plex sign-in ran out before it was finished. Nothing was saved. Try signing in again.")
    }

    @Test func savedPINSurvivesARestart() throws {
        let name = "BrowserSignInTests"
        let defaults = try #require(UserDefaults(suiteName: name))
        defer { defaults.removePersistentDomain(forName: name) }
        let pin = Pin(id: 9, code: "code-9", authToken: nil, expiresAt: "2000-01-01T00:30:00Z")
        BrowserSignIn.SavedPin.defaults(defaults, key: "pin").save(pin)
        #expect(BrowserSignIn.SavedPin.defaults(defaults, key: "pin").load() == pin)
        BrowserSignIn.SavedPin.defaults(defaults, key: "pin").save(nil)
        #expect(BrowserSignIn.SavedPin.defaults(defaults, key: "pin").load() == nil)
    }
}
