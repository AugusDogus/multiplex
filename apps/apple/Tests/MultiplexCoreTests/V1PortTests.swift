import Foundation
import Testing
@testable import MultiplexCore

private let pms = "10-0-0-2.abc.plex.direct"
private let archive = VerifiedServer(
    name: "Archive", machineIdentifier: "machine-2", uri: builtIn("https://10-0-0-3.abc.plex.direct:32400"),
    accessToken: "archive-token", local: false, relay: false
)

private func context(_ http: FakeHTTP) -> PlexContext {
    PlexContext(endpoints: .live, identity: Fixtures.identity, transport: http)
}

private func query(_ url: URL) -> [String: String] {
    Dictionary((URLComponents(url: url, resolvingAgainstBaseURL: false)?.queryItems ?? []).map { ($0.name, $0.value ?? "") }) { $1 }
}

private func item(_ json: String) throws -> MediaItem {
    try JSONDecoder().decode(MediaItem.self, from: Data(json.utf8))
}

private func episode(_ key: String, viewCount: Int = 0, offset: Int = 0, lastViewed: Int = 0) throws -> MediaItem {
    try item(#"""
    {"ratingKey":"\#(key)","key":"/library/metadata/\#(key)","type":"episode","title":"Episode \#(key)","duration":1000,
     "viewCount":\#(viewCount),"viewOffset":\#(offset),"lastViewedAt":\#(lastViewed),"Media":[{"Part":[{"key":"/p/\#(key)"}]}]}
    """#)
}

@Suite("Details page")
struct MediaDetailsTests {
    static let movie = #"""
    {"ratingKey":"101","key":"/library/metadata/101","type":"movie","title":"First Light","year":2024,"contentRating":"PG-13",
     "audienceRating":8.7,"rating":"7.9","duration":7200000,"viewOffset":4500000,"librarySectionID":1,"librarySectionTitle":"Movies",
     "Genre":[{"tag":"Science Fiction"},{"tag":"Drama"}],"Director":[{"tag":"Mara Voss"},{"tag":"Eli Hart"}],
     "Role":[{"tag":"Ana Reyes","role":"Captain"}],
     "Media":[{"container":"mkv","videoResolution":"1080","width":1920,"height":1080,"videoCodec":"h264","videoFrameRate":"24p",
       "bitrate":8000,"audioCodec":"ac3","audioChannels":6,
       "Part":[{"id":1,"key":"/p/1","file":"/media/101.mkv","size":4187593114,"duration":7200000,"Stream":[
         {"id":1,"streamType":1,"codec":"h264","width":1920,"height":1080,"bitDepth":8,"frameRate":23.976,"displayTitle":"1080p (H.264)"},
         {"id":2,"streamType":2,"codec":"ac3","channels":6,"language":"English","displayTitle":"English (AC3 5.1)","selected":true},
         {"id":3,"streamType":3,"codec":"srt","language":"English","displayTitle":"English (SRT)"}]}]}]}
    """#

    @Test func movieFactsFollowV1Order() throws {
        let movie = try item(Self.movie)
        #expect(movie.detailTitle == "First Light")
        #expect(movie.detailSubtitle == nil)
        #expect(movie.directedBy == "Directed by Mara Voss, Eli Hart")
        #expect(movie.detailFacts == ["2024", "2h", "PG-13"])
        #expect(movie.ratingPercent == "87%")
        #expect(movie.rating == 7.9)
        #expect(movie.timeLeft == "45m left")
        #expect(movie.librarySectionID?.key == "1")
        #expect(movie.technicalFacts == [
            MediaFact("Video", "1080p (H.264)"), MediaFact("Audio", "English (AC3 5.1)"), MediaFact("Subtitles", "English (SRT)"),
        ])
    }

    @Test func getInfoListsMediaFileAndEveryStream() throws {
        let versions = try item(Self.movie).versions
        let version = try #require(versions.first)
        #expect(versions.count == 1 && version.label == "Media")
        #expect(version.facts.map(\.value) == ["MKV", "1080p (1920×1080)", "H.264", "24p", "8.0 Mbps", "AC3", "6"])
        let file = try #require(version.files.first)
        #expect(file.path == "/media/101.mkv")
        #expect(file.facts == [MediaFact("Size", "3.9 GB"), MediaFact("Duration", "2h")])
        #expect(file.streams.map(\.kind) == ["Video", "Audio", "Subtitle"])
        #expect(file.streams[0].facts.contains(MediaFact("Frame rate", "23.976 fps")))
        #expect(file.streams[1].facts.contains(MediaFact("Selected", "Yes")))
    }

    @Test func showsAndEpisodesAreHeadedByTheShow() throws {
        let show = try item(#"{"ratingKey":"1","key":"/k","type":"show","title":"Orbital","childCount":2,"leafCount":5,"contentRating":"PG-13"}"#)
        #expect(show.detailFacts == ["2 seasons", "5 episodes", "PG-13"])
        let episode = try item(#"{"ratingKey":"2","key":"/k","type":"episode","title":"Orbit 1","grandparentTitle":"Orbital","parentIndex":1,"index":1,"duration":120000,"contentRating":"PG-13","grandparentThumb":"/show"}"#)
        #expect(episode.detailTitle == "Orbital")
        #expect(episode.detailSubtitle == "Orbit 1")
        #expect(episode.detailFacts == ["2m", "PG-13", "S1 · E1"])
        #expect(episode.episodeListLabel == "Episode 1 · 2m")
        #expect(episode.posterPath == "/show")
        let season = try item(#"{"ratingKey":"3","key":"/k","type":"season","title":"Season 1","parentTitle":"Orbital","leafCount":1}"#)
        #expect(season.detailTitle == "Orbital" && season.detailSubtitle == "Season 1")
        #expect(season.detailFacts == ["1 episode"])
    }

    @Test func missingOrOddFieldsNeverCostTheItem() throws {
        let bare = try item(#"{"ratingKey":"1","key":"/k","type":"movie","title":"X","rating":{"odd":1},"childCount":"3"}"#)
        #expect(bare.rating == nil && bare.childCount == 3)
        #expect(bare.detailFacts.isEmpty && bare.technicalFacts.isEmpty && bare.versions.isEmpty && bare.ratingPercent == nil)
    }

    @Test func lastWatchedReadsAsDays() throws {
        let now = Date(timeIntervalSince1970: 1_700_000_000)
        func label(daysAgo: Int) throws -> String? {
            try episode("1", lastViewed: 1_700_000_000 - daysAgo * 86_400).lastWatchedLabel(now: now, locale: Locale(identifier: "en_US"))
        }
        #expect(try label(daysAgo: 0) == "Watched today")
        #expect(try label(daysAgo: 1) == "Watched yesterday")
        #expect(try label(daysAgo: 3) == "Watched 3 days ago")
        #expect(try label(daysAgo: 30)?.hasPrefix("Watched Oct") == true)
        #expect(try episode("1").lastWatchedLabel(now: now) == nil)
    }

    @Test func formatsMatchV1() {
        #expect(MediaFormat.initials("Ana Reyes") == "AR")
        #expect(MediaFormat.initials("Cher") == "C")
        #expect(MediaFormat.bitrate(kbps: 640) == "640 kbps")
        #expect(MediaFormat.fileSize(bytes: 512) == "512 B")
        #expect(MediaFormat.fileSize(bytes: 850_000_000) == "811 MB")
        #expect(MediaFormat.fileSize(bytes: 0) == nil)
    }
}

@Suite("Next episode")
struct NextEpisodeTests {
    private func season(_ key: String, index: Int, watched: Bool = false) throws -> MediaItem {
        try item(#"{"ratingKey":"\#(key)","key":"/k","type":"season","title":"S\#(index)","index":\#(index),"leafCount":2,"viewedLeafCount":\#(watched ? 2 : 0)}"#)
    }

    @Test func picksTheOneInProgressThenTheFirstUnwatchedThenTheFirst() throws {
        let watched = try episode("1", viewCount: 1), fresh = try episode("2"), later = try episode("3")
        #expect(NextEpisode.pick(from: [watched, fresh, later])?.ratingKey == "2")
        let started = try episode("3", offset: 10, lastViewed: 5), older = try episode("4", offset: 10, lastViewed: 2)
        #expect(NextEpisode.pick(from: [fresh, started, older])?.ratingKey == "3")
        #expect(NextEpisode.pick(from: [watched, try episode("2", viewCount: 1)])?.ratingKey == "1")
        #expect(NextEpisode.pick(from: []) == nil)
    }

    @Test func showsSkipFinishedSeasonsAndLeaveSpecialsForLast() async throws {
        let seasons = [try season("s0", index: 0), try season("s2", index: 2), try season("s1", index: 1, watched: true)]
        #expect(NextEpisode.ordered(seasons).map(\.ratingKey) == ["s1", "s2", "s0"])
        let episodes: [String: [MediaItem]] = [
            "s1": [try episode("11", viewCount: 1), try episode("12", viewCount: 1)],
            "s2": [try episode("21", viewCount: 1), try episode("22")],
            "s0": [try episode("01")],
        ]
        let target = try await NextEpisode.target(inShowSeasons: seasons) { episodes[$0.ratingKey] ?? [] }
        #expect(target?.episode.ratingKey == "22")
        #expect(target?.season.map(\.ratingKey) == ["21", "22"])
    }

    @Test func finishedShowsStartOver() async throws {
        let seasons = [try season("s1", index: 1, watched: true), try season("s2", index: 2, watched: true)]
        let done = [try episode("11", viewCount: 1)]
        let target = try await NextEpisode.target(inShowSeasons: seasons) { _ in done }
        #expect(target?.episode.ratingKey == "11")
        #expect(try await NextEpisode.target(inShowSeasons: []) { _ in done } == nil)
    }
}

@Suite("Library browsing")
struct LibraryBrowseTests {
    static let meta = #"""
    {"MediaContainer":{"totalSize":11,"size":1,"Meta":{"Type":[
      {"key":"/library/sections/2/all?type=2","type":"show","title":"TV Shows","active":true,
       "Filter":[{"filter":"genre","filterType":"string","key":"/library/sections/2/genre?type=2","title":"Genre"},
                 {"filter":"unwatchedLeaves","filterType":"boolean","key":"/library/sections/2/unwatchedLeaves?type=2","title":"Unwatched"}],
       "Sort":[{"key":"titleSort","title":"Title","defaultDirection":"asc"},{"key":"year","title":"Year","defaultDirection":"desc"}]},
      {"key":"/library/sections/2/all?type=4","type":"episode","title":"Episodes"}]},"Metadata":[]}}
    """#

    private func types() async throws -> [LibraryType] {
        let http = FakeHTTP(["\(pms)/library/sections/2/all": FakeHTTP.json(Self.meta)])
        let types = try await LibraryClient.types(context(http), Fixtures.server, sectionKey: "2")
        #expect(query(try #require(await http.requests.first).url)["includeMeta"] == "1")
        return types
    }

    @Test func typesCarryTheServersFiltersAndSorts() async throws {
        let types = try await types()
        #expect(types.map(\.title) == ["TV Shows", "Episodes"])
        #expect(types.map(\.number) == ["2", "4"])
        #expect(types[0].filters.map(\.isToggle) == [false, true])
        #expect(types[1].filters.isEmpty && types[1].sorts.isEmpty)
    }

    @Test func queryStartsAtTitleAscendingAndFlipsTheActiveSort() async throws {
        let types = try await types()
        let title = types[0].sorts[0], year = types[0].sorts[1]
        let start = LibraryQuery()
        #expect(start.items.map(\.1) == ["titleSort:asc"])
        #expect(start.activeType(in: types)?.title == "TV Shows")
        #expect(start.choosing(sort: title).descending)
        let byYear = start.choosing(sort: year)
        #expect(byYear.descending && byYear.sortKey == "year")
        #expect(!byYear.choosing(sort: year).descending)
    }

    @Test func filtersToggleAndTypesStartOver() async throws {
        let types = try await types()
        let genre = types[0].filters[0], unwatched = types[0].filters[1]
        let filtered = LibraryQuery().toggling(genre, value: "4").toggling(unwatched)
        #expect(filtered.filters == ["genre": "4", "unwatchedLeaves": "1"])
        #expect(filtered.toggling(genre, value: "5").filters["genre"] == "5")
        #expect(filtered.toggling(genre, value: "4").filters == ["unwatchedLeaves": "1"])
        #expect(!filtered.clearingFilters().isFiltered)
        let episodes = filtered.choosing(sort: types[0].sorts[1]).selecting(type: types[1])
        #expect(episodes == LibraryQuery(typeNumber: "4"))
        #expect(episodes.activeType(in: types)?.title == "Episodes")
    }

    @Test func categoriesOpenTheLibraryFiltered() {
        let query = LibraryQuery(category: LibraryCategory(key: "/library/sections/1/all?type=1&genre=3&sort=year&X-Plex-Token=t", title: "Comedy"), sectionType: "movie")
        #expect(query == LibraryQuery(typeNumber: "1", filters: ["genre": "3"]))
        let untyped = LibraryCategory(key: "/library/sections/2/all?genre=3", title: "Comedy")
        #expect(LibraryQuery(category: untyped, sectionType: "show") == LibraryQuery(sectionType: "show").toggling(
            LibraryFilter(filter: "genre", filterType: "string", key: "/g", title: "Genre"), value: "3"
        ))
        #expect(!LibraryQuery(category: LibraryCategory(key: "/library/sections/1/all", title: "All"), sectionType: "movie").isFiltered)
    }

    @Test func browseSendsTheQueryAndPages() async throws {
        let http = FakeHTTP(["\(pms)/library/sections/1/all": FakeHTTP.json(#"""
        {"MediaContainer":{"totalSize":61,"offset":60,"Metadata":[{"ratingKey":"1","key":"/k","type":"movie","title":"X"}]}}
        """#)])
        let page = try await LibraryClient.browse(
            context(http), Fixtures.server, sectionKey: "1", query: LibraryQuery(typeNumber: "1", filters: ["genre": "3"]), start: 60
        )
        #expect(page.totalSize == 61 && !page.hasMore)
        let sent = query(try #require(await http.requests.first).url)
        #expect(sent == ["type": "1", "genre": "3", "sort": "titleSort:asc", "X-Plex-Container-Start": "60", "X-Plex-Container-Size": "60"])
    }

    @Test func filterValuesAndCategoriesReadTheirDirectories() async throws {
        let http = FakeHTTP([
            "\(pms)/library/sections/2/genre": FakeHTTP.json(#"{"MediaContainer":{"Directory":[{"key":"4","title":"Drama"}]}}"#),
            "\(pms)/library/sections/2/categories": FakeHTTP.json(#"{"MediaContainer":{"Directory":[{"key":"/library/sections/2/all?genre=4","title":"Drama","thumb":"/t"}]}}"#),
            "\(pms)/library/sections/9/categories": FakeHTTP.json("{}", status: 404),
        ])
        let filter = LibraryFilter(filter: "genre", filterType: "string", key: "/library/sections/2/genre?type=2", title: "Genre")
        #expect(try await LibraryClient.values(context(http), Fixtures.server, of: filter) == [LibraryFilterValue(key: "4", title: "Drama")])
        #expect(query(try #require(await http.requests.first).url) == ["type": "2"])
        #expect(try await LibraryClient.categories(context(http), Fixtures.server, sectionKey: "2").map(\.thumb) == ["/t"])
        #expect(try await LibraryClient.categories(context(http), Fixtures.server, sectionKey: "9").isEmpty)
    }

    @Test func homeHubsKeepPlexTitlesWithoutContinueWatchingOrPlaylists() async throws {
        let http = FakeHTTP(["\(pms)/hubs": FakeHTTP.json(#"""
        {"MediaContainer":{"Hub":[
          {"hubIdentifier":"home.continue","type":"mixed","title":"Continue Watching","size":1,"Metadata":[{"ratingKey":"1","key":"/k","type":"movie","title":"X"}]},
          {"hubIdentifier":"home.movies.recent","key":"/library/sections/1/all?sort=addedAt:desc","type":"movie","title":"Recently Added Movies","size":1,"more":true,
           "Metadata":[{"ratingKey":"1","key":"/k","type":"movie","title":"X"},{"type":"person","tag":"No key"}]},
          {"hubIdentifier":"home.television.recent","key":"/tv","type":"show","title":"Recently Added TV","size":1,"Metadata":[{"ratingKey":"2","key":"/k","type":"show","title":"Y"}]},
          {"hubIdentifier":"home.playlists","type":"playlist","title":"Recent Playlists","size":1,"Metadata":[{"ratingKey":"9","key":"/k","type":"playlist","title":"Friday"}]},
          {"hubIdentifier":"home.music.recent","type":"artist","title":"Recently Added Music","size":0}]}}
        """#)])
        let hubs = try await LibraryClient.homeHubs(context(http), Fixtures.server)
        #expect(hubs.map(\.title) == ["Recently Added Movies", "Recently Added TV"])
        #expect(hubs.map(\.hasFullList) == [true, false])
        #expect(hubs[0].items.count == 1)
    }

    @Test func relatedShelvesLeaveOutEmptyHubs() async throws {
        let http = FakeHTTP(["\(pms)/library/metadata/42/related": FakeHTTP.json(#"""
        {"MediaContainer":{"Hub":[
          {"hubIdentifier":"movie.similar","type":"movie","title":"Related Movies","size":1,"Metadata":[{"ratingKey":"1","key":"/k","type":"movie","title":"X"}]},
          {"hubIdentifier":"movie.same.actor","type":"movie","title":"More with Ana","size":0}]}}
        """#)])
        let hubs = try await LibraryClient.related(context(http), Fixtures.server, to: "42")
        #expect(hubs.map(\.title) == ["Related Movies"])
    }

    @Test func aPersonIsLookedForInFilmsAndShowsAndInEpisodesOnlyWhenInNeither() async throws {
        let sections = #"{"MediaContainer":{"Directory":[{"key":"1","type":"movie","title":"Movies"},{"key":"2","type":"show","title":"TV"},{"key":"3","type":"artist","title":"Music"}]}}"#
        func rows(_ title: String?, _ type: String) -> String {
            let row = title.map { #"{"ratingKey":"\#($0)","key":"/k","type":"\#(type)","title":"\#($0)"}"# } ?? ""
            return #"{"MediaContainer":{"Metadata":[\#(row)]}}"#
        }
        func http(film: String?) -> FakeHTTP {
            FakeHTTP([
                "\(pms)/library/sections": FakeHTTP.json(sections),
                "\(pms)/library/sections/1/all": FakeHTTP.json(rows(film, "movie")),
                "\(pms)/library/sections/2/all": FakeHTTP.json(rows(film == nil ? "Guest" : nil, "episode")),
            ])
        }
        let actor = try await Appearances.load(context(http(film: "Heat")), Fixtures.server, person: "5")
        #expect(actor.rows.map(\.title) == ["Movies"])
        #expect(actor.rows.flatMap(\.items).map(\.title) == ["Heat"])
        let credit = try JSONDecoder().decode([MediaTag].self, from: Data(#"[{"tag":"Al","filter":"actor=5","id":7},{"tag":"Bo","id":"9"},{"tag":"Cy"}]"#.utf8))
        #expect(credit.map(\.personID) == ["5", "9", nil])
    }

    @Test func lettersFindWhereTheirTitlesStart() async throws {
        let http = FakeHTTP(["\(pms)/library/sections/1/firstCharacter": FakeHTTP.json(
            ##"{"MediaContainer":{"Directory":[{"title":"#","size":9,"key":"%23"},{"title":"A","size":63},{"title":"C","size":4}]}}"##
        )])
        let byTitle = LibraryQuery(sectionType: "movie")
        let letters = try await LibraryClient.letters(context(http), Fixtures.server, sectionKey: "1", query: byTitle)
        #expect(letters.map { LibraryLetter.offset(of: $0, in: letters) } == [0, 9, 72])
        #expect(query(try #require(await http.requests.first).url)["sort"] == nil)
    }

    @Test func titleArtAndChaptersComeFromAnItemsOwnMetadata() throws {
        let item = try Lenient.decode(MediaItem.self, from: Data(#"""
        {"ratingKey":"1","key":"/library/metadata/1","type":"movie","title":"X",
         "Image":[{"type":"coverPoster","url":"/poster"},{"type":"clearLogo","url":"/logo"},{"type":"broken"}],
         "Chapter":[{"index":1,"tag":"Opening","startTimeOffset":0,"thumb":"/c1"},{"index":2,"startTimeOffset":60000}]}
        """#.utf8))
        #expect(item.titleArtPath == "/logo")
        #expect(item.chapters.map(\.label) == ["Opening", "Chapter 2"])
        #expect(item.chapters.map(\.startMs) == [0, 60_000])
        // Continue Watching is cached between launches, so both survive being written back.
        #expect(try JSONDecoder().decode(MediaItem.self, from: JSONEncoder().encode(item)) == item)
    }

    @Test func hubGridsFollowTheHubsOwnKey() async throws {
        let http = FakeHTTP(["\(pms)/library/sections/1/all": FakeHTTP.json(#"{"MediaContainer":{"totalSize":0}}"#)])
        _ = try await LibraryClient.hubPage(context(http), Fixtures.server, key: "/library/sections/1/all?type=1&sort=addedAt:desc")
        let sent = query(try #require(await http.requests.first).url)
        #expect(sent["sort"] == "addedAt:desc" && sent["type"] == "1" && sent["X-Plex-Container-Start"] == "0")
    }

    /// Opening a library on another server makes that server current, which stops playback and leaves
    /// the room, so the current server's own libraries always come first.
    @Test func openingStaysOnTheActiveServerThenPrefersTheLastLibraryThenPins() throws {
        func section(_ key: String) throws -> LibrarySection {
            try JSONDecoder().decode(LibrarySection.self, from: Data(#"{"key":"\#(key)","type":"movie","title":"L\#(key)"}"#.utf8))
        }
        let home = ServerLibraries(server: Fixtures.server, load: .loaded(sections: [try section("1")], hasLiveTV: true))
        let other = ServerLibraries(server: archive, load: .loaded(sections: [try section("7"), try section("8")], hasLiveTV: false))
        let servers = [home, other]
        let pin = PinnedSource(section: try section("8"), server: archive)
        let gone = LibraryRef.section(server: "machine-9", key: "1")
        func open(_ last: LibraryRef?, pins: [PinnedSource] = [], active: String? = "machine-1") -> LibraryRef? {
            LibraryRef.opening(last: last, pins: pins, servers: servers, activeServer: active)
        }
        let elsewhere = LibraryRef.section(server: "machine-2", key: "7")
        #expect(open(elsewhere) == .section(server: "machine-1", key: "1"))
        #expect(open(nil, pins: [pin]) == .section(server: "machine-1", key: "1"))
        #expect(open(elsewhere, pins: [pin], active: "machine-2") == elsewhere)
        #expect(open(.liveTV(server: "machine-1")) == .liveTV(server: "machine-1"))
        #expect(open(.downloads) == .downloads)
        #expect(open(gone, pins: [pin], active: "machine-2") == .section(server: "machine-2", key: "8"))
        #expect(open(gone) == .section(server: "machine-1", key: "1"))
        #expect(open(nil, active: "machine-2") == .section(server: "machine-2", key: "7"))
        #expect(LibraryRef.opening(last: nil, pins: [], servers: [ServerLibraries(server: archive, load: .failed)], activeServer: nil) == nil)
        let saved = try JSONEncoder().encode(LibraryRef.section(server: "a", key: "1"))
        #expect(try JSONDecoder().decode(LibraryRef.self, from: saved) == .section(server: "a", key: "1"))
    }

    @Test func openingLeavesAServerWithoutLibrariesOnlyWhenNothingUsesIt() throws {
        let section = try JSONDecoder().decode(LibrarySection.self, from: Data(#"{"key":"7","type":"movie","title":"L7"}"#.utf8))
        let other = ServerLibraries(server: archive, load: .loaded(sections: [section], hasLiveTV: false))
        let there = LibraryRef.section(server: "machine-2", key: "7")
        func open(_ load: ServerLibraries.Load, isInUse: Bool = false) -> LibraryRef? {
            LibraryRef.opening(last: there, pins: [], servers: [ServerLibraries(server: Fixtures.server, load: load), other], activeServer: "machine-1", isInUse: isInUse)
        }
        #expect(open(.loading) == nil)
        #expect(open(.failed) == there)
        #expect(open(.failed, isInUse: true) == nil)
        #expect(open(.loaded(sections: [], hasLiveTV: false), isInUse: true) == nil)
    }

    @Test func shareLinksNameTheServer() throws {
        let link = try #require(MultiplexDeepLink.to(try episode("203"), on: Fixtures.server).webURL)
        #expect(link.absoluteString == "https://multiplex.gg/item/203?server=machine-1")
    }
}

@Suite("Search across servers")
struct SearchAcrossServersTests {
    static let hubs = #"""
    {"MediaContainer":{"Hub":[{"type":"movie","title":"Movies","Metadata":[{"ratingKey":"101","key":"/k","type":"movie","title":"First Light","year":2024}]},
      {"type":"episode","title":"Episodes","Metadata":[{"ratingKey":"203","key":"/k","type":"episode","title":"Light","grandparentTitle":"Orbital","parentIndex":1,"index":1}]}]}}
    """#

    @Test func everyServerAnswersAndEachHitNamesItsServerAndType() async throws {
        let http = FakeHTTP([
            "\(pms)/hubs/search": FakeHTTP.json(Self.hubs),
            "10-0-0-3.abc.plex.direct/hubs/search": FakeHTTP.json(Self.hubs),
        ])
        let found = try await LibraryClient.search(context(http), [Fixtures.server, archive], query: "light")
        #expect(found.sections.map(\.group.label) == ["Movies", "Episodes"])
        #expect(found.sections[0].results.map(\.server.name) == ["Home", "Archive"])
        #expect(Set(found.sections[0].results.map(\.id)).count == 2)
        #expect(found.sections[0].results[0].detail == "2024 · Movie")
        #expect(found.sections[1].results[0].detail == "Orbital · S1 · E1 · Episode")
        #expect(await Set(http.requests.map { $0.headers["X-Plex-Token"] }) == ["server-token", "archive-token"])
    }

    @Test func collectionsAreAskedForAndOpenOnTheServerTheyAreOn() async throws {
        let http = FakeHTTP([
            "\(pms)/hubs/search": FakeHTTP.json(#"{"MediaContainer":{"Hub":[{"type":"photo","title":"Photos","Metadata":[{"ratingKey":"7","key":"/k","type":"photo","title":"Heist"}]},{"type":"collection","title":"Collections","size":0}]}}"#),
            "10-0-0-3.abc.plex.direct/hubs/search": FakeHTTP.json(#"{"MediaContainer":{"Hub":[{"type":"collection","title":"Collections","size":1,"Metadata":[{"ratingKey":"901","key":"/library/collections/901/children","type":"collection","title":"Heists","thumb":"/c/901","childCount":"4"}]}]}}"#),
        ])
        let found = try await LibraryClient.search(context(http), [Fixtures.server, archive], query: "heist")
        #expect(await http.requests.allSatisfy { query($0.url)["includeCollections"] == "1" })
        #expect(found.sections.map(\.group.label) == ["Collections", "Photos"])
        let hit = try #require(found.sections.first?.results.first)
        #expect(hit.server == archive)
        #expect(hit.detail == "4 items · Collection")
        #expect(hit.item.posterPath == "/c/901")
        #expect(hit.item.detailFacts == ["4 items"])
        let collection = try #require(PlexCollection(hit.item))
        #expect(collection.ratingKey == "901" && collection.title == "Heists" && collection.childCount == 4)
        #expect(PlexCollection(try #require(found.sections.last?.results.first?.item)) == nil)
    }

    @Test func peopleAreFoundEachOnceWithTheLibrariesTheyAreIn() async throws {
        let http = FakeHTTP([
            "\(pms)/hubs/search": FakeHTTP.json(#"""
            {"MediaContainer":{"Hub":[
              {"type":"actor","title":"Actors","Directory":[
                {"tag":"Ana Reyes","key":"/library/sections/1/all?actor=5","librarySectionTitle":"Movies"},
                {"tag":"Ana Reyes","key":"/library/sections/2/all?actor=5","librarySectionTitle":"TV Shows","thumb":"https://people/5.jpg"},
                {"tag":"No Page"}]},
              {"type":"director","title":"Directors","Directory":[{"tag":"Ana Reyes","key":"/library/sections/1/all?director=5","librarySectionTitle":"Movies"}]},
              {"type":"genre","title":"Genres","Directory":[{"tag":"Anarchy","key":"/library/sections/1/all?genre=9"}]},
              {"type":"collection","title":"Collections","Metadata":[{"ratingKey":"901","key":"/k","type":"collection","title":"Ana"}]},
              {"type":"movie","title":"Movies","Metadata":[{"ratingKey":"101","key":"/k","type":"movie","title":"Anabel"}]}]}}
            """#),
        ])
        let found = try await LibraryClient.search(context(http), [Fixtures.server], query: "ana")
        #expect(found.people.map(\.name) == ["Ana Reyes", "Ana Reyes"])
        #expect(found.people.map(\.personID) == ["5", nil])
        #expect(found.people.map(\.libraries) == [["Movies", "TV Shows"], ["Movies"]])
        #expect(found.people.first?.thumb == "https://people/5.jpg")
        #expect(found.people.last?.path == "/library/sections/1/all?director=5")
        #expect(found.sectionsAbovePeople.map(\.group) == [.movies] && found.sectionsBelowPeople.map(\.group) == [.collections])
    }

    @Test func oneServerDownStillShowsTheRest() async throws {
        let http = FakeHTTP(["\(pms)/hubs/search": FakeHTTP.json(Self.hubs)])
        let found = try await LibraryClient.search(context(http), [Fixtures.server, archive], query: "light")
        #expect(found.unreachable == ["Archive"] && !found.isEmpty)
        // Asked for no number, a server lists only three of each kind.
        #expect(await http.requests.allSatisfy { $0.url.query?.contains("limit=20") == true })
        do throws(PlexError) {
            _ = try await LibraryClient.search(context(FakeHTTP([:])), [Fixtures.server, archive], query: "light")
            Issue.record("expected a failure when no server answers")
        } catch {
            if case .transport = error { return }
            Issue.record("unexpected \(error)")
        }
    }
}

@Suite("Lobby roster")
struct LobbyRosterTests {
    static let me = PlexUser(id: 37, uuid: "u", username: "viewer37", title: "Viewer 37", thumb: nil)

    private func room(_ users: String) throws -> Room {
        try JSONDecoder().decode(Room.self, from: Data(#"{"id":"r","title":"First Light","users":[\#(users)]}"#.utf8))
    }

    @Test func listsEveryoneInvitedNotOnlyWhoIsConnected() throws {
        let room = try room(#"{"id":37,"title":"Viewer 37"},{"id":81,"title":"Viewer 81"},{"id":82,"title":"Viewer 82"}"#)
        let friends = [PlexFriend(id: 81, title: "Alex", username: "viewer81", thumb: "/a")]
        let seats = [Seat(username: "viewer37", isReady: true), Seat(username: "viewer81", isReady: nil)]
        let list = LobbyRoster.participants(room: room, seats: seats, localUser: Self.me, friends: friends)
        #expect(list.map(\.name) == ["Viewer 37", "Viewer 81", "Viewer 82"])
        #expect(list.map(\.status.label) == ["In lobby", "In lobby", "Invited"])
        #expect(list.map(\.isLocal) == [true, false, false])
        #expect(list.map(\.isHost) == [true, false, false])
        #expect(list[1].thumb == "/a")
    }

    @Test func localViewerCountsBeforeTheirSeatArrivesAndPlexSeatsMatchByID() throws {
        let room = try room(#"{"id":81,"title":"Sam"},{"id":37,"title":"Viewer 37"}"#)
        let seats = [Seat(username: #"{"userID":"81","deviceName":"TV"}"#, isReady: false)]
        let list = LobbyRoster.participants(room: room, seats: seats, localUser: Self.me)
        #expect(list.map(\.status) == [.inLobby, .inLobby])
        #expect(list.count == 2)
    }

    @Test func displayNamesAndUsernamesOfOnePersonAreOneRow() throws {
        let list = LobbyRoster.participants(
            room: try room(#"{"id":37,"title":"Viewer 37"},{"id":1,"title":"Viewer 1"}"#),
            seats: [Seat(username: "viewer1", isReady: true)],
            localUser: Self.me
        )
        #expect(list.map(\.name) == ["Viewer 37", "Viewer 1"])
        #expect(list.map(\.status) == [.inLobby, .inLobby])
    }

    @Test func aSecondDeviceIsNotAnotherPerson() throws {
        let seats = ["viewer37", "viewer37_", #"{"userID":"81"}"#, #"{"userID":"81"}_"#].map { Seat(username: $0, isReady: true) }
        let list = LobbyRoster.participants(
            room: try room(#"{"id":37,"title":"Viewer 37"},{"id":81,"title":"Sam"}"#), seats: seats, localUser: Self.me
        )
        #expect(list.map(\.name) == ["Viewer 37", "Sam"])
        #expect(list.map(\.status) == [.inLobby, .inLobby])
        #expect(seats[1].isSeat(of: "viewer37") && !seats[1].isSeat(of: "viewer3"))
    }

    @Test func aPersonIsReadyOnceAllTheirDevicesAre() throws {
        let room = try room(#"{"id":37,"title":"Viewer 37"},{"id":81,"title":"Sam"}"#)
        let seats = [Seat(username: "Sam", isReady: true), Seat(username: "Sam_", isReady: false), Seat(username: "jo", isReady: true), Seat(username: "jo_", isReady: true)]
        let list = LobbyRoster.participants(room: room, seats: seats, localUser: Self.me)
        #expect(list.map(\.name) == ["Viewer 37", "Sam", "jo"])
        #expect(list.map(\.isReady) == [nil, false, true])
    }

    @Test func connectedPeoplePlexDidNotListStillShow() throws {
        let list = LobbyRoster.participants(
            room: try room(#"{"id":81,"title":"Sam"}"#),
            seats: [Seat(username: "viewer37", isReady: true), Seat(username: "jo", isReady: true)],
            localUser: Self.me
        )
        #expect(list.map(\.name) == ["Sam", "Viewer 37", "jo"])
        #expect(list.map(\.status) == [.invited, .inLobby, .inLobby])
    }

    @Test func aDeviceJoinsByAccountAndDeviceAndIsFoundByThatAgain() throws {
        let name = try SeatName.of(userID: 37, identity: ClientIdentity(clientIdentifier: "phone-1", platform: "iOS", device: "iPhone"))
        #expect(name == #"{"deviceIdentifier":"phone-1","deviceName":"Multiplex iOS","userID":"37"}"#)
        #expect(SeatName.account(name) == 37)
        #expect(SeatName.account(name + "__") == 37)
        #expect(SeatName.account(#"{"userID":37}"#) == 37)
        for unknown in ["viewer37", "{", #"{"userID":"me"}"#, #"{"deviceName":"TV"}"#] { #expect(SeatName.account(unknown) == nil) }
    }

    @Test func nobodyIsEverCalledByTheJSONTheyJoinedWith() throws {
        func seat(_ id: Int, _ device: String) -> Seat { Seat(username: #"{"userID":"\#(id)","deviceIdentifier":"\#(device)"}"#, isReady: true) }
        let seats = [seat(37, "phone"), seat(37, "tv"), seat(90, "tv"), seat(90, "phone"), seat(91, "tv"), Seat(username: #"{"userID":"92","devi"#, isReady: nil)]
        let list = LobbyRoster.participants(
            room: try room(""), seats: seats, localUser: Self.me, friends: [PlexFriend(id: 90, title: "Pat", username: "pat", thumb: "/pat")]
        )
        #expect(list.map(\.name) == ["Viewer 37", "Pat", "Plex user", "Plex user"])
        #expect(list.map(\.isLocal) == [true, false, false, false])
        #expect(Set(list.map(\.id)).count == list.count)
    }

    @Test func whoeverIsHereWatchesOnceTheRoomPlays() throws {
        func standings(isPlaying: Bool) throws -> [String] {
            LobbyRoster.participants(
                room: try room(#"{"id":37,"title":"Viewer 37"},{"id":81,"title":"Sam"},{"id":82,"title":"Alex"}"#),
                seats: [Seat(username: "viewer37", isReady: true), Seat(username: "Sam", isReady: false)], isPlaying: isPlaying, localUser: Self.me
            ).map(\.standing)
        }
        #expect(try standings(isPlaying: false) == ["Ready", "In lobby", "Invited"])
        #expect(try standings(isPlaying: true) == ["Watching", "Watching", "Invited"])
    }

    @Test func hintSaysWhatWillHappen() throws {
        let me = Seat(username: "viewer37", isReady: true)
        func hint(_ users: String, seats: [Seat] = [], needsRejoin: Bool = false, playing: Bool = false) throws -> String {
            LobbyRoster.hint(
                participants: LobbyRoster.participants(room: try room(users), seats: seats, localUser: Self.me),
                needsRejoin: needsRejoin, isPlaying: playing
            )
        }
        let both = #"{"id":37,"title":"Viewer 37"},{"id":81,"title":"Sam"}"#
        let sam = [Seat(username: "Sam", isReady: true)]
        #expect(try hint(#"{"id":37,"title":"Viewer 37"}"#, seats: [me]) == "Nobody else is invited yet. Invite friends, or start alone.")
        #expect(try hint(both, seats: [me]) == "Sam has not joined yet. You can start without them.")
        #expect(try hint(both, seats: [me] + sam) == "Everyone is here. Start when you like.")
        #expect(try hint(both, seats: [Seat(username: "Sam", isReady: false)]) == "Everyone is here. Start when you like.")
        #expect(try hint(both, seats: sam, needsRejoin: true) == "Join to open the player again.")
        #expect(try hint(both, playing: true).contains("Join"))
    }
}

@Suite("Account and queue")
struct AccountAndQueueTests {
    private func user(_ extra: String) throws -> PlexUser {
        try JSONDecoder().decode(PlexUser.self, from: Data(#"{"id":1,"uuid":"u","username":"v","title":"V"\#(extra)}"#.utf8))
    }

    @Test func plexPassReadsFromTheAccount() throws {
        let lifetime = try user(#","email":"v@example.invalid","subscription":{"active":true},"subscriptionDescription":"Lifetime Plex Pass""#)
        #expect(lifetime.email == "v@example.invalid" && lifetime.plexPassLabel == "Lifetime Plex Pass")
        #expect(try user(#","subscription":{"active":true}"#).plexPassLabel == "Plex Pass")
        let free = try user("")
        #expect(!free.hasPlexPass && free.plexPassLabel == "Upgrade to Plex Pass")
        #expect(PlexAccountPage.plexPass(for: free) != PlexAccountPage.plexPass(for: lifetime))
    }

    private func track(_ key: String) throws -> MediaItem {
        try item(#"{"ratingKey":"\#(key)","key":"/k/\#(key)","type":"track","title":"T\#(key)","Media":[{"Part":[{"key":"/p"}]}]}"#)
    }

    @Test func playNextGoesAfterTheCurrentTrackAndAddToQueueGoesLast() throws {
        var queue = try #require(PlayQueue(items: [try track("1"), try track("2")]))
        queue.enqueue([try track("3"), try episode("9")], next: true)
        queue.enqueue([try track("4")], next: false)
        #expect(queue.items.map(\.ratingKey) == ["1", "3", "2", "4"])
        #expect(queue.current.ratingKey == "1")
    }

    @Test func videosQueueLikeMusicAndNeverMixWithIt() throws {
        var queue = try #require(PlayQueue(items: [try episode("1")]))
        queue.enqueue([try episode("2"), try track("9")], next: false)
        queue.enqueue([try episode("3")], next: true)
        queue.enqueue([try episode("4")], next: false)
        #expect(queue.items.map(\.ratingKey) == ["1", "3", "2", "4"])
        queue.removeUpNext(at: 0)
        queue.removeUpNext(at: 7)
        #expect(queue.upNext.map(\.ratingKey) == ["2", "4"])
        let jumps = [queue.jump(toUpNext: 2), queue.jump(toUpNext: 1), queue.jump(toUpNext: 0)]
        #expect(jumps == [false, true, false])
        #expect(queue.current.ratingKey == "4" && queue.upNext.isEmpty)
    }

    @Test func queueActionsNeedSomethingPlayingOfTheSameKind() throws {
        let playing = try track("1"), album = try item(#"{"ratingKey":"5","key":"/k","type":"album","title":"A"}"#)
        func offers(_ item: MediaItem, while playing: MediaItem?, here: Bool = true, inRoom: Bool = false) -> Bool {
            QueueAction.isAvailable(for: item, playing: playing, isPlayingFromServer: here, isInRoom: inRoom)
        }
        let first = try episode("2"), show = try item(#"{"ratingKey":"6","key":"/k","type":"show","title":"S"}"#)
        #expect(offers(album, while: playing) && offers(show, while: first))
        #expect(!offers(album, while: playing, here: false) && !offers(album, while: nil))
        #expect(!offers(first, while: playing) && !offers(album, while: first))
        #expect(!offers(show, while: first, inRoom: true))
    }

    @Test func onlyMusicOutsideARoomHasTheLockScreenControls() throws {
        #expect(RemoteControls.areAvailable(for: try track("1"), isInRoom: false))
        #expect(!RemoteControls.areAvailable(for: try episode("2"), isInRoom: false))
        #expect(!RemoteControls.areAvailable(for: try track("1"), isInRoom: true))
    }
}

@Suite("Lists that play")
struct PlayListTests {
    private func item(_ fields: String) throws -> MediaItem {
        try JSONDecoder().decode(MediaItem.self, from: Data(#"{"ratingKey":"1","key":"/library/metadata/1","title":"T",\#(fields)}"#.utf8))
    }

    private let song = #""type":"track","duration":214000,"Media":[{"container":"mp3","Part":[{"key":"/p/1","container":"mp3"}]}]"#

    @Test func aListPlaysFromItsFirstTitleThatPlays() throws {
        let list = PlayList([try item(#""type":"album""#), try item(song), try item(song)])
        #expect(list.first?.type == "track")
        #expect(list.shuffles.count == 2)
        #expect(PlayList([try item(song)]).shuffles.isEmpty, "one song has no order to change")
        #expect(PlayList([try item(#""type":"show""#)]).first == nil)
    }

    @Test func aListIsCountedByWhatItHolds() throws {
        #expect(PlayList([try item(song), try item(song)]).summary == "2 songs · 8m")
        #expect(PlayList([try item(#""type":"album""#)]).summary == "1 album")
        #expect(PlayList([try item(#""type":"album""#), try item(song)]).count == "2 items")
        #expect(PlayList([]).count == "0 items")
    }

    @Test func aSongIsPlayedAndAnAlbumSaysWhoItIsBy() throws {
        let now = Date(timeIntervalSince1970: 1_000_000)
        #expect(try item(#""type":"track","lastViewedAt":999000"#).lastWatchedLabel(now: now) == "Played today")
        #expect(try item(#""type":"movie","lastViewedAt":999000"#).lastWatchedLabel(now: now) == "Watched today")
        #expect(try item(#""type":"album","parentTitle":"The Herd""#).detailSubtitle == "The Herd")
    }

    @Test func aPageIsTintedByTheColorNotTheGrey() throws {
        let grey: [UInt8] = [90, 90, 90, 255], red: [UInt8] = [200, 20, 20, 255]
        let mixed = try #require(AmbientColor(rgba: grey + grey + grey + red))
        #expect(mixed.red > 0.7 && mixed.green < 0.12)
        let plain = try #require(AmbientColor(rgba: grey + grey))
        #expect(abs(plain.red - plain.blue) < 0.001)
        #expect(AmbientColor(rgba: []) == nil)
    }
}
