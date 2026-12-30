import Foundation
import Testing
@testable import MultiplexCore

/// Counts views as a real server was measured to: one for a scrobble, and one for a report past the
/// threshold when the one before it was past the start and short of it.
private actor CountingServer: HTTPTransport {
    private let threshold: Double
    private var underway = false
    private var losing: Int
    private(set) var views = 0
    private(set) var placeMs = 0.0

    /// What the server had before.
    private let title: String

    init(threshold: Double, losing: Int = 0, title: String = #""ratingKey":"101""#) {
        self.title = #"{"MediaContainer":{"Metadata":[{"key":"/library/metadata/101","type":"movie","title":"Heat",\#(title)}]}}"#
        self.threshold = threshold
        self.losing = losing
    }

    func send(_ request: HTTPRequest, operation: String) async throws(PlexError) -> HTTPResponse {
        guard losing == 0 else {
            losing -= 1
            throw .transport(operation: operation, url: request.url.absoluteString, reason: "lost")
        }
        if request.url.path == "/library/metadata/101" { return HTTPResponse(status: 200, body: Data(title.utf8)) }
        let items = URLComponents(url: request.url, resolvingAgainstBaseURL: false)?.queryItems ?? []
        func number(_ name: String) -> Double { items.first { $0.name == name }?.value.flatMap(Double.init) ?? 0 }
        if request.url.path == "/:/scrobble" {
            views += 1
            placeMs = 0
        } else {
            let time = number("time")
            let reached = time >= number("duration") * threshold
            if reached, underway { views += 1 }
            underway = !reached && time > 0
            placeMs = reached ? 0 : time
        }
        return HTTPResponse(status: 200, body: Data("{}".utf8))
    }
}

@MainActor
@Suite("One view for each viewing")
struct ViewingTests {
    private let key = DownloadKey(profileUUID: "u", serverMachineIdentifier: Fixtures.server.machineIdentifier, ratingKey: "101")

    private func context(_ http: CountingServer) -> PlexContext {
        PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
    }

    /// Looks at the playhead once a second, as the player does, and stops at the last position.
    private func play(_ positions: [UInt64], isAudio: Bool, on http: CountingServer) async throws {
        let durationMs = try #require(positions.last)
        var viewing = Viewing(isAudio: isAudio)
        let reporter = ViewingReporter()
        func report(_ state: TimelineState, _ positionMs: UInt64) async throws {
            let isWatched = WatchRule.isWatched(positionMs: positionMs, durationMs: durationMs, isAudio: isAudio)
            let report = ProgressReport(
                ratingKey: "101", state: state, positionMs: positionMs, durationMs: durationMs,
                isWatched: isWatched, placeMs: viewing.placeMs
            )
            try await reporter.send(report, id: "101", context: context(http), server: Fixtures.server)
        }
        for (second, positionMs) in positions.enumerated() {
            let turn = viewing.note(positionMs: positionMs, durationMs: durationMs)
            if turn != nil || second % 10 == 9 { try await report(.playing, positionMs) }
        }
        // The player that ended says so, and says it again as it closes.
        try await report(.stopped, durationMs)
        try await report(.stopped, durationMs)
    }

    @Test func filmsAndSongsPlayedToTheEndCountOnceHoweverShortOrHurried() async throws {
        let whole = (0...100).map { UInt64($0) * 1000 }
        let seconds = (0...6).map { UInt64($0) * 1000 }
        let jumped: [UInt64] = [0, 1000, 97_000, 100_000]
        for (isAudio, threshold) in [(false, 0.9), (true, 0.991)] {
            for positions in [whole, seconds, jumped] {
                let http = CountingServer(threshold: threshold)
                try await play(positions, isAudio: isAudio, on: http)
                #expect(await http.views == 1, "audio \(isAudio), \(positions.count) looks")
            }
        }
    }

    @Test func aSongKeepsItsPlaceAlmostToTheEnd() {
        #expect(!WatchRule.isWatched(positionMs: 97_000, durationMs: 100_000, isAudio: true))
        #expect(WatchRule.isWatched(positionMs: 90_000, durationMs: 100_000, isAudio: false))
        #expect(!WatchRule.isWatched(positionMs: 0, durationMs: 0, isAudio: false))
        // A stream that ends just short has ended; one that broke off has not.
        #expect(WatchRule.reached(positionMs: 98_700, durationMs: 100_000, ended: true) == 100_000)
        #expect(WatchRule.reached(positionMs: 50_000, durationMs: 100_000, ended: true) == 50_000)
    }

    @Test func aReportLostOnTheWayCostsNoView() async throws {
        let http = CountingServer(threshold: 0.9, losing: 1)
        let reporter = ViewingReporter()
        func report(_ positionMs: UInt64) -> ProgressReport {
            ProgressReport(
                ratingKey: "101", state: .playing, positionMs: positionMs, durationMs: 100_000,
                isWatched: positionMs >= 90_000, placeMs: 85_000
            )
        }
        func send(_ positionMs: UInt64) async -> Bool {
            do throws(PlexError) {
                try await reporter.send(report(positionMs), id: "101", context: context(http), server: Fixtures.server)
                return true
            } catch { return false }
        }
        #expect(await send(50_000) == false)
        #expect(reporter.owes(report(92_000), id: "101"))
        #expect(await send(92_000))
        #expect(await http.views == 1)
        // Counted now, so a later report is not owed another view, and does not cause one.
        #expect(!reporter.owes(report(95_000), id: "101"))
        #expect(await send(95_000))
        #expect(await http.views == 1)
    }

    @Test func aTitleFinishedOfflineIsOneViewAndKeepsWhereItWasStartedAgain() async {
        let finished = OfflinePlaybackProgress(key: key, title: "Heat", positionMs: 100_000, durationMs: 100_000, isFinished: true, isAtEnd: true)
        let again = OfflinePlaybackProgress(key: key, title: "Heat", positionMs: 20_000, durationMs: 100_000, isFinished: true, isAtEnd: false)
        for (record, placeMs) in [(finished, 0.0), (again, 20_000)] {
            let http = CountingServer(threshold: 0.9)
            let waiting = await OfflinePlaybackProgress.flush(
                [record], profileUUID: "u", servers: [Fixtures.server], context: context(http), playing: key
            )
            #expect(waiting.flushedKeys.isEmpty)
            #expect(await http.views == 0)
            let sent = await OfflinePlaybackProgress.flush([record], profileUUID: "u", servers: [Fixtures.server], context: context(http))
            #expect(sent.flushedKeys == [key])
            #expect(await http.views == 1)
            #expect(await http.placeMs == placeMs)
        }
    }

    /// What becomes of a kept place, given what its server has of the title by then.
    @Test(arguments: [
        ("untouched", #""viewOffset":20000,"lastViewedAt":900"#, 50_000.0),
        ("already there", #""viewOffset":50400,"lastViewedAt":2000"#, 0),
        ("watched on elsewhere", #""viewOffset":70000,"lastViewedAt":2000"#, 0),
        ("finished elsewhere", #""viewCount":1,"lastViewedAt":2000"#, 0),
        ("elsewhere before that", #""viewOffset":70000,"lastViewedAt":900"#, 50_000),
        ("the clocks may differ", #""viewOffset":70000,"lastViewedAt":950"#, 0),
        ("no word of when", #""viewOffset":70000"#, 0),
    ])
    func aKeptPlaceNeverReplacesANewerOne(_ what: String, there: String, sentMs: Double) async {
        let http = CountingServer(threshold: 0.9, title: #""ratingKey":"101",\#(there)"#)
        let record = OfflinePlaybackProgress(
            key: key, title: "Heat", positionMs: 50_000, durationMs: 100_000, isFinished: false, isAtEnd: false,
            updatedAt: Date(timeIntervalSince1970: 1_000), known: KnownPlace(offsetMs: 20_000, viewCount: 0)
        )
        let result = await OfflinePlaybackProgress.flush([record], profileUUID: "u", servers: [Fixtures.server], context: context(http))
        #expect(result.flushedKeys == [key], "\(what)")
        #expect(await http.placeMs == sentMs, "\(what)")
    }

    @Test func aViewingTheServerCountedIsNotCountedAgain() async {
        let finished = OfflinePlaybackProgress(
            key: key, title: "Heat", positionMs: 100_000, durationMs: 100_000, isFinished: true, isAtEnd: true,
            updatedAt: Date(timeIntervalSince1970: 1_000), known: KnownPlace(offsetMs: 20_000, viewCount: 1)
        )
        for (views, sent) in [(1, 1), (2, 0)] {
            let http = CountingServer(threshold: 0.9, title: #""viewOffset":\#(views == 1 ? 20_000 : 0),"viewCount":\#(views),"ratingKey":"101""#)
            let result = await OfflinePlaybackProgress.flush([finished], profileUUID: "u", servers: [Fixtures.server], context: context(http))
            #expect(result.flushedKeys == [key])
            #expect(await http.views == sent)
        }
    }

    @Test func theReporterKnowsWhatTheServerHas() async throws {
        let reporter = ViewingReporter()
        reporter.opens("101", KnownPlace(offsetMs: 5_000, viewCount: 2))
        for (positionMs, known) in [(50_000, KnownPlace(offsetMs: 50_000, viewCount: 2)), (95_000, KnownPlace(offsetMs: 0, viewCount: 3)), (99_000, KnownPlace(offsetMs: 0, viewCount: 3))] {
            let report = ProgressReport(
                ratingKey: "101", state: .playing, positionMs: UInt64(positionMs), durationMs: 100_000, isWatched: positionMs >= 90_000, placeMs: 50_000
            )
            try await reporter.send(report, id: "101", context: context(CountingServer(threshold: 0.9)), server: Fixtures.server)
            #expect(reporter.known("101") == known)
        }
    }
}
