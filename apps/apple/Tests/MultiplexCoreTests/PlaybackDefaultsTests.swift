import Foundation
import Testing
@testable import MultiplexCore

/// The same rules, names and order as Android's `PlaybackDefaultsTest.kt`.
@Suite("Playback defaults")
struct PlaybackDefaultsTests {
    private static func stream(_ id: Int, _ type: Int, _ language: String?, selected: Bool = false, title: String? = nil, forced: Bool = false, sdh: Bool = false) -> [String: Any] {
        var stream: [String: Any] = ["id": id, "streamType": type, "selected": selected, "forced": forced, "hearingImpaired": sdh]
        stream["languageCode"] = language
        stream["title"] = title
        return stream
    }

    private static func film(_ streams: [[String: Any]]) throws -> MediaItem {
        let item: [String: Any] = ["ratingKey": "1", "key": "/library/metadata/1", "type": "movie", "title": "Heat", "Media": [["Part": [["id": 7, "key": "/part", "Stream": streams]]]]]
        return try JSONDecoder().decode(MediaItem.self, from: JSONSerialization.data(withJSONObject: item))
    }

    private static var streams: [[String: Any]] { [
        stream(1, 2, "jpn", selected: true), stream(2, 2, "eng", title: "Commentary"), stream(3, 2, "eng"),
        stream(10, 3, "eng", sdh: true), stream(11, 3, "eng"), stream(12, 3, "fre"),
    ] }

    private static func tracks(_ streams: [[String: Any]] = Self.streams, _ change: (inout PlaybackDefaults) -> Void) throws -> StreamChoice {
        var defaults = PlaybackDefaults()
        change(&defaults)
        return defaults.tracks(of: try film(streams), device: .named("English"))
    }

    @Test func untouchedSettingsLeaveEveryTrackToPlex() throws {
        #expect(try Self.tracks { _ in } == StreamChoice(audioID: 1, subtitleID: nil))
        #expect(!PlaybackDefaults().choosesTracks)
    }

    @Test func aPreferredLanguageTakesThePlainTrackElsePlexsOwn() throws {
        #expect(try Self.tracks { $0.audio = .named("English") }.audioID == 3)
        let commentary = [Self.stream(2, 2, "eng", selected: true, title: "Commentary"), Self.stream(3, 2, "eng")]
        #expect(try Self.tracks(commentary) { $0.audio = .named("English") }.audioID == 2)
        #expect(try Self.tracks { $0.audio = .named("German") }.audioID == 1)
        #expect(try Self.tracks { $0.subtitles = .named("French"); $0.showSubtitles = .always }.subtitleID == 12)
    }

    @Test func subtitlesShowWhenTheyAreAskedTo() throws {
        #expect(try Self.tracks { $0.showSubtitles = .always }.subtitleID == 11)
        #expect(try Self.tracks { $0.showSubtitles = .never }.subtitleID == nil)
        #expect(try Self.tracks { $0.showSubtitles = .foreignAudio }.subtitleID == 11)
        #expect(try Self.tracks { $0.showSubtitles = .foreignAudio; $0.audio = .named("English") }.subtitleID == nil)
        #expect(try Self.tracks { $0.showSubtitles = .foreignAudio; $0.audio = .named("Japanese") }.subtitleID == nil)
        let unknown = [Self.stream(1, 2, nil), Self.stream(11, 3, "eng")]
        #expect(try Self.tracks(unknown) { $0.showSubtitles = .foreignAudio }.subtitleID == nil)
        let forced = [Self.stream(3, 2, "eng"), Self.stream(11, 3, "eng"), Self.stream(13, 3, "eng", selected: true, forced: true)]
        #expect(try Self.tracks(forced) { $0.showSubtitles = .foreignAudio }.subtitleID == 13)
    }

    @Test func theLanguageAloneChangesWhichSubtitlesNotWhetherTheyShow() throws {
        #expect(try Self.tracks { $0.subtitles = .named("French") }.subtitleID == nil)
        let shown = [Self.stream(1, 2, "eng"), Self.stream(11, 3, "eng", selected: true), Self.stream(12, 3, "fra")]
        #expect(try Self.tracks(shown) { $0.subtitles = .named("French") }.subtitleID == 12)
    }

    @Test func anItemTakesTheChosenTracks() throws {
        let choice = StreamChoice(audioID: 3, subtitleID: 11)
        #expect(StreamChoice(try Self.film(Self.streams).selecting(choice)) == choice)
    }

    private actor Saved {
        private(set) var all: [TrackStreamSelection] = []
        func add(_ selection: TrackStreamSelection) { all.append(selection) }
    }

    /// A setting on this device changes nothing on the server until it has to make the stream.
    @MainActor @Test func theServerHearsOfTheSettingsOnlyBeforeItMakesTheStream() async throws {
        let film = try Self.film(Self.streams)
        let chosen = film.selecting(StreamChoice(audioID: 3, subtitleID: nil))
        let session = PlayerTrackSession()
        session.resetForItem(chosen, onServer: StreamChoice(film))
        #expect(session.committedState.selectedAudioID == 3)
        #expect(session.persistedSelection == TrackStreamSelection(audioStreamID: 1, subtitleStreamID: 0))

        let saved = Saved()
        let quality = session.setQuality(
            .p720, for: chosen, isVideoPresentation: true, serverName: "Den",
            reconcilePersist: { selection in await saved.add(selection) },
            readLiveSnapshot: { LivePlaybackSnapshot(positionMs: 0, autoplay: true) }
        )
        _ = await quality?.value
        #expect(await saved.all == [TrackStreamSelection(audioStreamID: 3, subtitleStreamID: 0)])
    }

    @Test func everyAppHasTheSameSettingsInTheSameOrder() {
        let none = PlaybackDefaults()
        #expect(PlaybackSetting.allCases.map(\.rawValue) == ["Quality at Home", "Quality Away", "Audio Language", "Subtitle Language", "Show Subtitles"])
        #expect(PlaybackSetting.allCases.map { $0.value(in: none) } == ["Original", "Original", "Set by Plex", "Set by Plex", "Set by Plex"])
        #expect(PlaybackSetting.homeQuality.choices(from: none).map(\.label) == ["Original", "1080p · 12 Mbps", "720p · 4 Mbps", "480p · 1.5 Mbps"])
        #expect(PlaybackSetting.showSubtitles.choices(from: none).map(\.label) == ["Set by Plex", "Always", "With Foreign Audio", "Never"])
        for setting in PlaybackSetting.allCases {
            for choice in setting.choices(from: none) {
                #expect(setting.value(in: choice.result) == choice.label)
                #expect(PlaybackDefaults(saved: choice.result.saved) == choice.result)
            }
        }
        #expect(PlaybackDefaults(saved: ["homeQuality": "p4320", "audio": "Klingon", "showSubtitles": "Sometimes"]) == none)
    }

    @Test func homeIsTheServersOwnNetwork() {
        var defaults = PlaybackDefaults()
        defaults.awayQuality = .p720
        #expect(defaults.quality(on: Fixtures.server) == (Fixtures.server.local ? .original : .p720))
    }

    @Test func aLanguageIsKnownByAnyOfItsCodes() {
        #expect(Language.of("ger") == .named("German"))
        #expect(Language.of("pt-BR") == .named("Portuguese"))
        #expect(Language.of("und") == nil)
        #expect(Language.of(nil) == nil)
    }

    private struct Vectors: Decodable {
        struct Case: Decodable {
            struct Preferences: Decodable {
                let audio: String?
                let subtitles: String?
                let show: String
            }

            struct Expected: Decodable {
                let audio: Int?
                let subtitle: Int?
            }

            let name: String
            let device: String?
            let preferences: Preferences
            let expect: Expected
        }

        let cases: [Case]
    }

    /// The streams of a case as Plex sends them, inside a title.
    private static func films(_ file: Data) throws -> [MediaItem] {
        let root = try #require(try JSONSerialization.jsonObject(with: file) as? [String: Any])
        let cases = try #require(root["cases"] as? [[String: Any]])
        return try cases.map { try film(try #require($0["streams"] as? [[String: Any]])) }
    }

    @Test func everyAppDecidesTheSharedCasesTheSameWay() throws {
        var root = URL(fileURLWithPath: #filePath)
        for _ in 0..<5 { root.deleteLastPathComponent() }
        let file = root.appendingPathComponent("spec/conformance/playback-preferences.vectors.json")
        let data = try Data(contentsOf: file)
        let cases = try JSONDecoder().decode(Vectors.self, from: data).cases
        #expect(!cases.isEmpty)
        let shows: [String: SubtitleMode] = ["plex": .plex, "always": .always, "foreign": .foreignAudio, "never": .never]
        for (shared, item) in zip(cases, try Self.films(data)) {
            var defaults = PlaybackDefaults()
            defaults.audio = .of(shared.preferences.audio)
            defaults.subtitles = .of(shared.preferences.subtitles)
            defaults.showSubtitles = try #require(shows[shared.preferences.show])
            let expected = StreamChoice(audioID: shared.expect.audio, subtitleID: shared.expect.subtitle)
            #expect(defaults.tracks(of: item, device: .of(shared.device)) == expected, "\(shared.name)")
        }
    }
}
