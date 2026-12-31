#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The page of a movie, show, episode, artist, album or photo album. It opens with what the tile
/// knew and always loads the full item, since tiles carry no credits.
struct TVDetailView: View {
    let item: MediaItem
    @State private var full: MediaItem?
    @State private var children: [MediaItem] = []
    /// Why `children` is not all there is.
    @State private var missing: Problem?
    /// An artist's songs, which the albums on the page only stand for.
    @State private var songs: [MediaItem] = []
    @State private var target: NextEpisode.Target?
    @State private var related: [SearchHub] = []
    @State private var isLoading = true
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    private struct LoadKey: Equatable {
        let ratingKey: String
        let revision: Int
    }

    private static let maxCast = 18
    /// The actions sit right above the first shelf's place, so the top of the next row shows.
    private static let headerHeight = TVFrame.shelfTop + TVFrame.gap

    private var shown: MediaItem { app.placed(full ?? item) }

    var body: some View {
        let spotlight = app.spotlight(for: shown)
        TVPage(resting: spotlight, isPinned: true) { _ in
            ScrollView {
                LazyVStack(alignment: .leading, spacing: theme.gap * 1.5) {
                    header(spotlight)
                    contents
                }
                .padding(.bottom, TVFrame.inset)
            }
            .scrollIndicators(.hidden)
        }
        .task(id: LoadKey(ratingKey: item.ratingKey, revision: app.readings)) { await load() }
        // It opens with what its tile knew, which is not all of it.
        .gap(full == nil)
    }

    private func header(_ spotlight: TVSpotlight) -> some View {
        VStack(alignment: .leading, spacing: theme.gap) {
            TVTitleBlock(spotlight: spotlight, showsCredit: true)
                .frame(minHeight: Self.headerHeight - TVFrame.inset, alignment: .topLeading)
                .padding(.top, TVFrame.inset)
            if ["artist", "album"].contains(item.type) {
                TVListActions(list: PlayList(item.type == "artist" ? songs : children), isLoading: isLoading)
            } else if item.type != "photoalbum" {
                HStack(spacing: theme.gap) {
                    TVItemActions(item: shown, target: target)
                    Spacer(minLength: 0)
                    technicalFacts
                }
                .focusSection()
            }
        }
        .padding(.horizontal, TVFrame.inset)
    }

    private var technicalFacts: some View {
        HStack(spacing: theme.gap / 2) {
            ForEach(shown.technicalFacts) { fact in
                BadgeLabel(text: fact.value, outlined: true)
                    .accessibilityLabel("\(fact.label): \(fact.value)")
            }
        }
    }

    /// Somebody the server has no number for still takes focus, so the row can be read through.
    private func castTile(_ person: MediaTag) -> some View {
        TVPersonTile(name: person.tag, detail: person.role, photo: person.thumb.flatMap(URL.init(string:))) {
            if let page = Person(person) { app.router.push(.person(page)) }
        }
        .accessibilityLabel([person.tag, person.role].compactMap { $0 }.joined(separator: " as "))
    }

    @ViewBuilder private var contents: some View {
        if let missing {
            LoadFailure(problem: missing) { Task { await load() } } shapes: { TVSkeletonShelf() }
        }
        switch item.type {
        case "show":
            if children.isEmpty, isLoading, missing == nil {
                TVSkeletonShelf()
            } else if !children.isEmpty {
                TVShelf("Seasons", items: children) { TVItemTile(item: $0, captioned: true, namesItself: true) }
            }
        case "artist":
            if !children.isEmpty { TVShelf("Albums", items: children) { TVItemTile(item: $0, shape: .album, captioned: true) } }
        case "album":
            TVTrackList(tracks: children)
        case "photoalbum":
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: TVFrame.gap), count: 4), spacing: TVFrame.gap) {
                ForEach(children) { photo in
                    TVItemTile(item: photo, shape: .photo, width: TVFrame.columnWidth(columns: 4))
                }
            }
            .padding(.horizontal, TVFrame.inset)
        default:
            EmptyView()
        }
        if let cast = full?.cast, !cast.isEmpty {
            TVShelf("Cast & Crew", items: cast.prefix(Self.maxCast).enumerated().map { Credit(id: $0.offset, person: $0.element) }) {
                castTile($0.person)
            }
        }
        ForEach(related) { TVHubShelf(hub: $0) }
    }

    /// The same person can hold two roles, so credits are told apart by their place.
    private struct Credit: Identifiable {
        let id: Int
        let person: MediaTag
    }

    private func load() async {
        defer { isLoading = false }
        for source in AppModel.Source.order(isEmpty: full == nil) { await load(from: source) }
    }

    private func load(from source: AppModel.Source) async {
        async let metadata = app.metadata(for: item.ratingKey, from: source)
        if item.playable == .video { target = NextEpisode.Target(episode: shown, season: target?.season ?? []) }
        if item.playable == nil {
            switch await app.children(of: item, from: source) {
            case let .loaded(all): (children, missing) = (all, nil)
            case let .failed(problem): missing = children.isEmpty ? problem : nil
            case .loading: break
            }
        }
        if item.type == "artist" {
            let all = await app.songs(by: item, from: source)
            if !all.isEmpty { songs = all }
        }
        if let loaded = await metadata { full = loaded }
        guard !Task.isCancelled else { return }
        switch item.type {
        case "show":
            if let next = await app.playTarget(for: item, from: source) { target = next }
        case "artist", "album", "photoalbum": break
        default:
            let season = item.type == "episode" ? await siblings(from: source) : []
            if shown.playable != nil { target = NextEpisode.Target(episode: shown, season: season) }
        }
        guard related.isEmpty, item.type == "movie" || item.type == "show" else { return }
        // An extra: the page is complete without it.
        let key = item.ratingKey
        related = Loadable(await app.fetch(from: source) { ctx, server throws(PlexError) in
            try await LibraryClient.related(ctx, server, to: key)
        }).value ?? []
    }

    /// The episode's season, so playback carries on through it.
    private func siblings(from source: AppModel.Source) async -> [MediaItem] {
        guard let season = item.parentRatingKey else { return [] }
        return Loadable(await app.fetch(from: source) { ctx, server throws(PlexError) in
            try await LibraryClient.children(ctx, server, of: season)
        }).value ?? []
    }
}

/// The songs of an album, or what a playlist holds. Songs play on from the one chosen, and the one playing is
/// marked. A film or an episode has a small picture, and opens its page.
struct TVTrackList: View {
    let tracks: [MediaItem]
    /// A playlist has songs by anybody, and numbers of its own.
    var isPlaylist = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let hasStills = tracks.contains(where: PlaylistPicture.isStill)
        LazyVStack(spacing: 0) {
            // The same title can be on a playlist twice, so a row is its place in the list.
            ForEach(Array(tracks.enumerated()), id: \.offset) { offset, track in
                Button { if track.playable == .audio { app.play(track, queue: tracks) } else { app.open(track) } } label: {
                    HStack(spacing: theme.gap / 2) {
                        Text("\(isPlaylist ? offset + 1 : track.index ?? offset + 1)")
                            .font(theme.font(.overline).monospacedDigit())
                            .opacity(0.7)
                            .frame(width: theme.gap * 1.25, alignment: .trailing)
                        if track.playable == .audio { names(of: track) } else { TVFilmLabel(item: app.placed(track), hasStills: hasStills) }
                        Spacer(minLength: theme.gap / 2)
                        if app.player.current?.ratingKey == track.ratingKey {
                            Image(systemName: "speaker.wave.2.fill").accessibilityLabel("Playing")
                        } else if track.playable != .audio, let length = track.runtimeLabel {
                            Text(length).font(theme.font(.overline).monospacedDigit()).opacity(0.7)
                        } else if let length = track.duration, length > 0 {
                            Text(PlaybackClock.text(UInt64(max(0, length).whole))).font(theme.font(.overline).monospacedDigit()).opacity(0.7)
                        }
                    }
                    .lineLimit(1)
                }
                .buttonStyle(TVRowStyle())
                .modifier(OffersFocus())
                .contextMenu { MediaItemMenu(app: app, item: track) }
            }
        }
        // Leaves the right side to the picture and, once something plays, to its controls.
        .frame(width: TVFrame.copyWidth + TVFrame.poster / 2)
        .padding(.leading, TVFrame.inset - theme.gap * 0.75)
        .focusSection()
    }

    @ViewBuilder private func names(of song: MediaItem) -> some View {
        Text(song.title).font(theme.font(.caption).weight(.semibold))
        if isPlaylist, let artist = song.grandparentTitle ?? song.parentTitle {
            Text(artist).font(theme.font(.overline)).opacity(0.7)
        }
    }
}

/// A film or an episode in a playlist: a small picture, what it is, and how far it was watched.
private struct TVFilmLabel: View {
    let item: MediaItem
    /// Whether some picture in the list is wider than a poster. Titles begin at one line.
    let hasStills: Bool
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        PlaylistPicture(item: item, poster: TVFrame.menuItem, still: TVFrame.menuItem * 2, hasStills: hasStills)
            .padding(.vertical, theme.gap / 4)
        VStack(alignment: .leading, spacing: 0) {
            Text(item.detailTitle).font(theme.font(.caption).weight(.semibold))
            HStack(spacing: theme.gap / 4) {
                Text(item.playlistLine(withLength: false))
                if item.isWatched {
                    Image(systemName: "checkmark.circle.fill").accessibilityLabel("Watched").accessibilityRemoveTraits(.isSelected)
                }
            }
            .font(theme.font(.overline))
            .opacity(0.7)
        }
    }
}

/// Someone: a round portrait, their name, and their part or where they were found.
struct TVPersonTile: View {
    let name: String
    let detail: String?
    let photo: URL?
    let action: () -> Void
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Button(action: action) {
            VStack(spacing: theme.gap / 2) {
                PersonAvatar(name: name, url: photo, size: TVFrame.avatar)
                    .hoverEffect(.highlight)
                VStack(spacing: 0) {
                    Text(name)
                        .font(theme.font(.overline).weight(.semibold))
                        .foregroundStyle(theme.palette.textPrimary.color)
                    Text(detail ?? " ")
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
                .lineLimit(1)
                .modifier(ClearsFocusedArt())
            }
            .frame(width: TVFrame.avatar)
        }
        .buttonStyle(.borderless)
        .buttonBorderShape(.circle)
        .accessibilityLabel([name, detail ?? ""].filter { !$0.isEmpty }.joined(separator: ", "))
    }
}

/// A season: its show's seasons as tabs, a row of episodes, and the focused episode's actions below.
struct TVSeasonView: View {
    let season: MediaItem
    @State private var seasons: [MediaItem] = []
    @State private var selected: String
    @State private var episodes: [String: [MediaItem]] = [:]
    /// Why a season's episodes are not here.
    @State private var missing: [String: Problem] = [:]
    @State private var current: MediaItem?
    @FocusState private var focused: String?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    private struct LoadKey: Equatable {
        let season: String
        let revision: Int
    }

    init(season: MediaItem) {
        self.season = season
        _selected = State(initialValue: season.ratingKey)
    }

    var body: some View {
        let shown = episodes[selected]
        TVPage(resting: app.spotlight(for: season)) { spotlight in
            if let spotlight {
                TVTitleBlock(spotlight: spotlight)
                    .padding(.leading, TVFrame.inset)
                    .padding(.top, TVFrame.inset)
            }
            VStack(alignment: .leading, spacing: theme.gap * 1.25) {
                if let shown {
                    row(shown)
                } else if let problem = missing[selected] {
                    LoadFailure(problem: problem) { Task { await load(selected) } } shapes: { TVSkeletonShelf() }
                } else {
                    TVSkeletonShelf()
                }
                if let current {
                    TVItemActions(item: current, target: NextEpisode.Target(episode: current, season: shown ?? []))
                        .padding(.leading, TVFrame.inset)
                        .focusSection()
                }
            }
            .frame(width: TVFrame.screenWidth, alignment: .leading)
            .offset(y: TVFrame.shelfTop)
            if seasons.count > 1 {
                TVTabs(tabs: seasons.map { ($0.ratingKey, $0.title) }, selection: $selected)
            }
        }
        .task(id: app.serverReturns) {
            guard let show = season.parentRatingKey else { return }
            for source in AppModel.Source.order(isEmpty: seasons.isEmpty) {
                let all = Loadable(await app.fetch(from: source) { ctx, server throws(PlexError) in
                    try await LibraryClient.children(ctx, server, of: show, includeMarkers: false)
                }).value ?? []
                if !all.isEmpty { seasons = all.filter { $0.type == "season" } }
            }
        }
        .task(id: LoadKey(season: selected, revision: app.readings)) { await load(selected) }
    }

    private func row(_ shown: [MediaItem]) -> some View {
        ScrollView(.horizontal) {
            LazyHStack(alignment: .top, spacing: TVFrame.gap) {
                ForEach(shown) { episode in
                    TVTile(
                        label: [episode.episodeCode, episode.title].compactMap { $0 }.joined(separator: ", "),
                        artwork: app.artwork(episode.thumb ?? episode.backdropPath, width: TVFrame.still * displayScale, aspect: MultiplexTile.Shape.still.aspect),
                        shape: .still,
                        progress: app.placed(episode).progressFraction,
                        caption: TVCaption(title: episode.title, detail: episode.episodeListLabel),
                        spotlight: app.spotlight(for: episode)
                    ) {
                        app.play(episode, episodeQueue: shown)
                    } overlay: {
                        if episode.isWatched { TVWatchedMark() }
                    }
                    .contextMenu { MediaItemMenu(app: app, item: episode) }
                    .focused($focused, equals: episode.ratingKey)
                }
            }
            .scrollTargetLayout()
        }
        .scrollIndicators(.hidden)
        .scrollClipDisabled()
        .scrollTargetBehavior(.viewAligned)
        .scrollPosition(id: .constant(current?.ratingKey), anchor: .leading)
        .contentMargins(.horizontal, TVFrame.inset, for: .scrollContent)
        .focusSection()
        .defaultFocus($focused, current?.ratingKey, priority: .userInitiated)
        .onChange(of: focused) { _, key in
            if let episode = shown.first(where: { $0.ratingKey == key }) { current = episode }
        }
        // A sideways scroll view takes all the height it is offered; the actions go right below it.
        .fixedSize(horizontal: false, vertical: true)
        .onAppear {
            if app.router.takeAwaitedFocus() { focused = current?.ratingKey ?? shown.first?.ratingKey }
        }
        .id(selected)
    }

    private func load(_ key: String) async {
        for source in AppModel.Source.order(isEmpty: episodes[key] == nil) { await load(key, from: source) }
    }

    private func load(_ key: String, from source: AppModel.Source) async {
        let result = Loadable(await app.fetch(from: source) { ctx, server throws(PlexError) in
            try await LibraryClient.children(ctx, server, of: key)
        })
        guard !Task.isCancelled else { return }
        switch result {
        case let .loaded(loaded):
            episodes[key] = loaded
            missing[key] = nil
            // Keeps the episode after a refresh; a newly shown season starts at the next one to watch.
            current = loaded.first { $0.ratingKey == current?.ratingKey } ?? NextEpisode.pick(from: loaded) ?? loaded.first
        case let .failed(problem):
            if episodes[key] == nil { missing[key] = problem.after("This season's episodes did not load.") }
        case .loading:
            break
        }
    }
}
#endif
