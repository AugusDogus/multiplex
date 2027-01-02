#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The page of a movie, show, season, episode, artist or album. It opens with what the list row
/// knew and always loads the full item, since rows carry no credits.
struct DetailView: View {
    let item: MediaItem
    @State private var full: MediaItem?
    @State private var children: [MediaItem] = []
    /// Why `children` is not all there is.
    @State private var missing: Problem?
    /// An artist's songs, which the albums on the page only stand for.
    @State private var songs: [MediaItem] = []
    @State private var target: NextEpisode.Target?
    /// Play was pressed before it was known what it starts.
    @State private var isPlayWanted = false
    @State private var isLoading = true
    @State private var isSavingWatched = false
    /// Everything above the page: status bar, navigation bar and any banner.
    @State private var topInset: CGFloat = 0
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale
    @Environment(\.horizontalSizeClass) private var sizeClass
    @State private var isScrolled = false

    private static let maxCast = 18

    private struct LoadKey: Equatable {
        let ratingKey: String
        let revision: Int
    }

    private var shown: MediaItem { app.placed(full ?? item) }
    private var isCompact: Bool { CardLayout.isCompact(sizeClass) }
    private var isMusic: Bool { ["artist", "album"].contains(item.type) }
    /// Played as a list, and not something to tick off as watched.
    private var holdsList: Bool { isMusic || item.type == "photoalbum" }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: theme.gap * 1.4) {
                header
                if let summary = shown.summary, !summary.isEmpty {
                    AboutCard(summary: summary)
                        .padding(.horizontal, theme.edgeInset)
                }
                if !shown.technicalFacts.isEmpty { technicalStrip }
                childSection
                castSection
            }
            .padding(.bottom, theme.gap * 1.5)
            .background(alignment: .top) { PageBackdrop(path: shown.backdropPath, topInset: topInset) }
        }
        // On an iPad the breadcrumb sits on the page under the tab bar, so content must not show through.
        // At the top there is only artwork behind it, which the hard edge would cut in two.
        .scrollEdgeEffectStyle(isCompact || !isScrolled ? .automatic : .hard, for: .top)
        .onScrollGeometryChange(for: Bool.self) { $0.contentOffset.y + $0.contentInsets.top > 0 } action: { isScrolled = $1 }
        .onGeometryChange(for: CGFloat.self) { $0.safeAreaInsets.top } action: { topInset = $0 }
        .navigationTitle(shown.title)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .principal) { Breadcrumb(app: app, theme: theme, item: shown) }
        }
        .task(id: LoadKey(ratingKey: item.ratingKey, revision: app.readings)) { await load() }
        .refreshable {
            app.viewerAsks()
            await load()
        }
        // It opens with what its tile knew, which is not all of it.
        .gap(full == nil)
    }

    // MARK: Header

    private var header: some View {
        let posterWidth = isCompact ? theme.gap * 6.2 : theme.posterWidth
        let shape: MultiplexTile.Shape = isMusic ? .album : .poster
        return VStack(alignment: .leading, spacing: theme.gap) {
            HStack(alignment: .center, spacing: theme.gap) {
                VStack(spacing: theme.gap / 2) {
                    PagePoster(path: shown.posterPath, width: posterWidth, shape: shape, symbol: isMusic ? "music.note" : "film")
                    if let timeLeft = shown.timeLeft {
                        Text(timeLeft)
                            .font(theme.fineFont.weight(.semibold))
                            .foregroundStyle(theme.palette.onAccent.color)
                            .frame(width: posterWidth)
                            .padding(.vertical, theme.gap / 3)
                            .background(theme.palette.accent.color, in: RoundedRectangle(cornerRadius: theme.tileRadius))
                    }
                }
                titleBlock
            }
            if holdsList { listActions } else { actions }
            downloadLine
        }
        .padding(.horizontal, theme.edgeInset)
        .padding(.top, theme.gap)
    }

    private var titleBlock: some View {
        VStack(alignment: .leading, spacing: theme.gap * 0.4) {
            FlowLayout(spacing: theme.gap / 3) {
                BadgeLabel(text: shown.typeLabel)
                if let library = libraryTitle { BadgeLabel(text: library, outlined: true) }
                if let server = app.server { BadgeLabel(text: server.name, outlined: true) }
            }
            Text(shown.detailTitle)
                .font(isCompact ? theme.font(.body).weight(.semibold) : theme.font(.display))
                .foregroundStyle(theme.palette.textPrimary.color)
                .accessibilityAddTraits(.isHeader)
            if let subtitle = shown.detailSubtitle {
                Text(subtitle)
                    .font(isCompact ? theme.font(.caption) : theme.font(.title))
                    .foregroundStyle(theme.palette.textPrimary.color.opacity(0.8))
            }
            if let directors = shown.directedBy {
                Text(directors)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
            facts
            if let genres = shown.genres, !genres.isEmpty {
                FlowLayout(spacing: theme.gap / 2) {
                    ForEach(genres, id: \.tag) { BadgeLabel(text: $0.tag) }
                }
            }
            if let rating = shown.ratingPercent {
                Label(rating, systemImage: "star.fill")
                    .font(theme.font(.overline))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .accessibilityLabel("Rated \(rating)")
            }
        }
        .fixedSize(horizontal: false, vertical: true)
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    /// Year, runtime, rating. An episode's `S1 · E1` opens its season.
    private var facts: some View {
        FlowLayout(spacing: theme.gap / 2) {
            ForEach(shown.detailFacts, id: \.self) { fact in
                if fact == shown.episodeCode, let season = shown.parentRatingKey {
                    Button(fact) { Task { await app.open(ratingKey: season) } }
                        .buttonStyle(.plain)
                        .accessibilityHint("Opens the season")
                } else {
                    Text(fact)
                }
            }
        }
        .font(theme.font(.overline))
        .foregroundStyle(theme.palette.textSecondary.color)
    }

    private var libraryTitle: String? {
        shown.librarySectionTitle ?? app.libraryRef(for: shown).flatMap { app.section(for: $0)?.title }
    }

    /// Where this item's copy stands; the menu starts, cancels and removes it.
    @ViewBuilder private var downloadLine: some View {
        if let entry = app.downloads.entry(for: shown.ratingKey, serverMachineIdentifier: app.server?.machineIdentifier) {
            Text(app.standing(of: entry))
                .font(theme.font(.caption).monospacedDigit())
                .foregroundStyle(entry.status.isFailed ? theme.palette.warning.color : theme.palette.textSecondary.color)
        }
    }

    /// Play or Resume and Watch Together, then the rest. A phone gives the first two a line of their own,
    /// and one each when large text leaves no room for both.
    private var actions: some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            if isCompact {
                ViewThatFits(in: .horizontal) {
                    line { playButton(fills: true); watchTogetherButton(fills: false) }
                    VStack(spacing: theme.gap / 2) { playButton(fills: true); watchTogetherButton(fills: true) }
                }
                line { otherActions }
            } else {
                ViewThatFits(in: .horizontal) {
                    line { playButton(fills: false); watchTogetherButton(fills: false); otherActions }
                    VStack(alignment: .leading, spacing: theme.gap / 2) {
                        line { playButton(fills: false); watchTogetherButton(fills: false) }
                        line { otherActions }
                    }
                }
            }
        }
        .font(theme.font(.caption).weight(.medium))
    }

    private var listActions: some View {
        ListActions(
            list: PlayList(item.type == "artist" ? songs : children),
            isLoading: isLoading && isMusic,
            holdsSongs: isMusic,
            title: shown.detailTitle,
            link: app.server.flatMap { MultiplexDeepLink.to(shown, on: $0).webURL }
        )
    }

    private func line(@ViewBuilder _ buttons: () -> some View) -> some View {
        HStack(spacing: theme.gap / 2, content: buttons)
    }

    private func playButton(fills: Bool) -> some View {
        let isMissing = target == nil && !isLoading
        return Button {
            if target == nil { isPlayWanted = true } else { play() }
        } label: {
            ZStack {
                // As wide for either word.
                ForEach(["Play", "Resume"], id: \.self) { ActionLabel($0, "play.fill").hidden().accessibilityHidden(true) }
                ActionLabel(target?.episode.playVerb ?? shown.playVerb, "play.fill", isBusy: isPlayWanted)
            }
            .frame(maxWidth: fills ? .infinity : nil)
        }
        .multiplexButton(prominent: true)
        .disabled(isMissing)
        .opacity(isMissing ? MultiplexTokens.Primitive.sheetScrimOpacity : 1)
    }

    private func play() {
        isPlayWanted = false
        if let target { app.play(target.episode, episodeQueue: target.season) }
    }

    @ViewBuilder private func watchTogetherButton(fills: Bool) -> some View {
        if MediaMenu.canWatchTogether(shown) {
            Button { app.inviteToWatch(shown) } label: {
                ActionLabel(WatchTogetherCopy.title, "person.2.fill").frame(maxWidth: fills ? .infinity : nil)
            }
            .multiplexButton()
        }
    }

    @ViewBuilder private var otherActions: some View {
        Button { Task { await toggleWatched() } } label: {
            if isSavingWatched {
                ProgressView()
            } else {
                Image(systemName: shown.isWatched ? "checkmark.circle.fill" : "checkmark").accessibilityHidden(true)
            }
        }
        .multiplexButton(shape: .circle)
        .disabled(isSavingWatched)
        .accessibilityLabel(shown.isWatched ? "Mark Unwatched" : "Mark Watched")
        if let server = app.server, let link = MultiplexDeepLink.to(shown, on: server).webURL {
            ShareLink(item: link, subject: Text(shown.detailTitle)) {
                ActionLabel("Share", "square.and.arrow.up")
            }
            .multiplexButton()
        }
        let menu = MediaItemMenu(app: app, item: shown, place: .ownPage)
        if !menu.isEmpty {
            Menu { menu } label: { Image(systemName: "ellipsis") }
                .multiplexButton(shape: .circle)
                .accessibilityLabel("More actions")
        }
    }

    // MARK: Below the header

    private var technicalStrip: some View {
        let layout = isCompact
            ? AnyLayout(VStackLayout(alignment: .leading, spacing: theme.gap * 0.7))
            : AnyLayout(HStackLayout(alignment: .top, spacing: theme.gap))
        return PageCard {
            layout {
                ForEach(shown.technicalFacts) { fact in
                    VStack(alignment: .leading, spacing: theme.gap / 5) {
                        Text(fact.label).foregroundStyle(theme.palette.textSecondary.color)
                        Text(fact.value)
                            .fontWeight(.medium)
                            .foregroundStyle(theme.palette.textPrimary.color)
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .accessibilityElement(children: .combine)
                }
            }
            .font(theme.font(.overline))
        }
        .padding(.horizontal, theme.edgeInset)
    }

    @ViewBuilder private var childSection: some View {
        if let missing { LoadFailure(problem: missing) { Task { await load() } } shapes: { SkeletonShelves(shape: isMusic ? .album : .poster, count: 1) } }
        switch item.type {
        case "show" where !children.isEmpty:
            MultiplexShelf("Seasons", items: children) { SeasonCard(season: $0) }
        case "season" where !children.isEmpty:
            VStack(alignment: .leading, spacing: theme.gap * 0.7) {
                SectionTitle(MediaFormat.count(children.count, "episode") ?? "Episodes")
                LazyVGrid(
                    columns: isCompact ? [GridItem(.flexible())] : [GridItem(.adaptive(minimum: theme.posterWidth * 2), spacing: theme.gap)],
                    alignment: .leading,
                    spacing: theme.gap * 0.7
                ) {
                    ForEach(children) { episode in
                        EpisodeRow(episode: episode) { app.play(episode, episodeQueue: children) }
                    }
                }
                .padding(.horizontal, theme.edgeInset)
            }
        case "artist" where !children.isEmpty:
            MultiplexShelf("Albums", items: children) { ItemCard(item: $0, shape: .album) }
        case "album" where !children.isEmpty:
            VStack(alignment: .leading, spacing: theme.gap / 2) {
                SectionTitle(PlayList(children).summary)
                TrackList(tracks: children)
            }
        case "photoalbum":
            LazyVGrid(columns: CardLayout.grid(for: .photo, theme: theme, isCompact: isCompact).columns, alignment: .leading, spacing: theme.gap) {
                ForEach(children) {
                    ItemCard(item: $0, shape: .photo, width: CardLayout.grid(for: .photo, theme: theme, isCompact: isCompact).width)
                }
            }
            .padding(.horizontal, theme.edgeInset)
        default:
            EmptyView()
        }
        if isLoading, missing == nil, children.isEmpty, full == nil || item.playable == nil { skeleton }
    }

    /// What the page is about, in the shape it will have.
    @ViewBuilder private var skeleton: some View {
        switch item.type {
        case "season":
            let width = EpisodeRow.stillWidth(theme)
            SkeletonRows(
                picture: CGSize(width: width, height: width / CGFloat(MultiplexTokens.Primitive.tileStill.ratio)),
                lines: 3, spacing: theme.gap * 0.7, heading: (SectionTitle.font(theme, isCompact: isCompact), theme.gap * 0.7)
            )
        case "album": SkeletonRows.songs(theme, heading: SectionTitle.font(theme, isCompact: isCompact))
        case "artist": SkeletonShelves(shape: .album)
        case "photoalbum": SkeletonGrid(shape: .photo)
        default: SkeletonShelves()
        }
    }

    @ViewBuilder private var castSection: some View {
        if let cast = full?.cast, !cast.isEmpty {
            VStack(alignment: .leading, spacing: theme.gap * 0.7) {
                SectionTitle("Cast & Crew")
                ScrollView(.horizontal) {
                    LazyHStack(alignment: .top, spacing: theme.gap * 0.7) {
                        ForEach(Array(cast.prefix(Self.maxCast).enumerated()), id: \.offset) { _, person in
                            CastMember(person: person)
                        }
                    }
                }
                .scrollIndicators(.hidden)
                .contentMargins(.horizontal, theme.edgeInset, for: .scrollContent)
            }
        }
    }

    // MARK: Loading

    private func load() async {
        defer {
            isLoading = false
            isPlayWanted = false
        }
        for source in AppModel.Source.order(isEmpty: full == nil) { await load(from: source) }
    }

    private func load(from source: AppModel.Source) async {
        async let metadata = app.metadata(for: item.ratingKey, from: source)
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
        guard !Task.isCancelled, !isMusic, item.type != "photoalbum" else { return }
        switch item.type {
        case "season":
            target = NextEpisode.pick(from: children).map { NextEpisode.Target(episode: $0, season: children) }
        case "show":
            if let next = await app.playTarget(for: item, seasons: children, from: source) { target = next }
        default:
            target = shown.playable == nil ? nil : NextEpisode.Target(episode: shown, season: [])
        }
        if isPlayWanted, target != nil { play() }
    }

    private func toggleWatched() async {
        isSavingWatched = true
        await app.setWatched(!shown.isWatched, for: shown)
        isSavingWatched = false
    }
}

/// `Movies › First Light`: the library an item is in and, for an episode or season, its show.
///
/// Lives in the toolbar, which can render before the environment reaches it.
private struct Breadcrumb: View {
    let app: AppModel
    let theme: MultiplexTheme
    let item: MediaItem

    var body: some View {
        let library = app.libraryRef(for: item)
        HStack(spacing: theme.gap / 3) {
            if let library, let title = item.librarySectionTitle ?? app.section(for: library)?.title {
                crumb(title) { app.openLibrary(library) }
                separator
            }
            if let show = showCrumb {
                crumb(show.title) {
                    Task { await app.open(ratingKey: show.key) }
                }
                separator
            }
            Text(item.title)
                .foregroundStyle(theme.palette.textPrimary.color)
                .lineLimit(1)
        }
        .font(theme.font(.overline))
    }

    private var showCrumb: (title: String, key: String)? {
        let show: (String?, String?) = switch item.type {
        case "episode": (item.grandparentTitle, item.grandparentRatingKey)
        case "season": (item.parentTitle, item.parentRatingKey)
        default: (nil, nil)
        }
        guard let title = show.0, let key = show.1 else { return nil }
        return (title, key)
    }

    private func crumb(_ title: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title)
                .foregroundStyle(theme.palette.textSecondary.color)
                .lineLimit(1)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .layoutPriority(1)
    }

    private var separator: some View {
        Image(systemName: "chevron.right")
            .font(theme.fineFont)
            .foregroundStyle(theme.palette.textTertiary.color)
            .accessibilityHidden(true)
    }
}

/// Rounded card on a page.
struct PageCard<Content: View>: View {
    @ViewBuilder let content: () -> Content
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let shape = RoundedRectangle(cornerRadius: theme.sheetRadius * 0.75)
        content()
            .padding(theme.gap)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(theme.palette.surface1.color, in: shape)
            .overlay { shape.strokeBorder(theme.hairlineColor, lineWidth: CGFloat(theme.capabilities.minStrokePx)) }
    }
}

/// Heading over a part of a page.
struct SectionTitle: View {
    let text: String
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    init(_ text: String) { self.text = text }

    var body: some View {
        // The size of a shelf's heading, which stands on the same page.
        Text(text)
            .font(Self.font(theme, isCompact: sizeClass == .compact))
            .foregroundStyle(theme.palette.textPrimary.color)
            .padding(.horizontal, theme.edgeInset)
            .accessibilityAddTraits(.isHeader)
    }

    static func font(_ theme: MultiplexTheme, isCompact: Bool) -> Font { isCompact ? theme.font(.body).weight(.bold) : theme.font(.title) }
}

struct AboutCard: View {
    let summary: String
    /// Longer summaries start folded.
    var foldedLength = 280
    @State private var isExpanded = false
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let folds = summary.count > foldedLength
        PageCard {
            VStack(alignment: .leading, spacing: theme.gap / 2) {
                Text("About")
                    .font(theme.font(.caption).weight(.semibold))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .accessibilityAddTraits(.isHeader)
                Text(summary)
                    .font(theme.font(.overline))
                    .lineSpacing(theme.gap / 3)
                    .foregroundStyle(theme.palette.textPrimary.color.opacity(0.9))
                    .lineLimit(folds && !isExpanded ? 6 : nil)
                if folds {
                    Button(isExpanded ? "Show less" : "Read more") { isExpanded.toggle() }
                        .font(theme.font(.overline).weight(.medium))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .buttonStyle(.plain)
                }
            }
        }
    }
}

/// A season's poster with its episode count and how much of it is watched.
private struct SeasonCard: View {
    let season: MediaItem
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let width = MultiplexTile.width(for: .poster, theme: theme, isCompact: CardLayout.isCompact(sizeClass))
        MultiplexTile(
            title: season.title,
            subtitle: season.leafCount.flatMap { MediaFormat.count($0, "episode") },
            artwork: app.artwork(season.thumb ?? season.parentThumb, width: width * displayScale, aspect: MultiplexTile.Shape.poster.aspect),
            shape: .poster,
            progress: season.watchedFraction,
            width: width,
            action: { app.open(season) }
        )
        .overlay(alignment: .topTrailing) {
            Menu { MediaItemMenu(app: app, item: season, place: .inParent) } label: { CardMenuLabel() }
                .accessibilityLabel("More actions for \(season.title)")
        }
    }
}

/// An episode in its season: the still plays it, the text opens its page.
private struct EpisodeRow: View {
    let episode: MediaItem
    let play: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        HStack(alignment: .center, spacing: theme.gap * 0.7) {
            still
            Button { app.open(episode) } label: {
                VStack(alignment: .leading, spacing: theme.gap / 5) {
                    Text(episode.title)
                        .font(theme.font(.overline).weight(.medium))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .lineLimit(2)
                    HStack(spacing: theme.gap / 4) {
                        Text(episode.episodeListLabel)
                        if episode.isWatched {
                            Image(systemName: "checkmark.circle.fill").accessibilityLabel("Watched").accessibilityRemoveTraits(.isSelected)
                        }
                    }
                    if let summary = episode.summary, !summary.isEmpty {
                        Text(summary)
                            .lineLimit(2)
                            .multilineTextAlignment(.leading)
                    }
                }
                .font(theme.fineFont)
                .foregroundStyle(theme.palette.textSecondary.color)
                .frame(maxWidth: .infinity, alignment: .leading)
                .contentShape(Rectangle())
            }
            .multiplexPressStyle()
            .accessibilityHint("Opens the episode")
        }
        .contextMenu { MediaItemMenu(app: app, item: episode, place: .inParent) }
    }

    static func stillWidth(_ theme: MultiplexTheme) -> CGFloat { theme.gap * 7.6 }

    private var still: some View {
        let aspect = MultiplexTokens.Primitive.tileStill
        let width = Self.stillWidth(theme)
        let playSize = theme.gap * 2.5
        return Button(action: play) {
            theme.palette.surface3.color
                .frame(width: width, height: width / CGFloat(aspect.ratio))
                .overlay {
                    Picture(url: app.artwork(episode.thumb, width: width * displayScale, aspect: aspect)) { image in
                        image.resizable().scaledToFill()
                    } placeholder: {
                        Color.clear
                    }
                }
                .overlay {
                    Image(systemName: "play.fill")
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.onAccent.color)
                        .frame(width: playSize, height: playSize)
                        .background(theme.palette.accent.color, in: Circle())
                }
                .overlay(alignment: .bottomLeading) {
                    if let progress = app.placed(episode).progressFraction {
                        MultiplexTokens.dark.textPrimary.color
                            .frame(width: width * progress, height: CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx))
                    }
                }
                .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
        }
        .multiplexTileStyle()
        .accessibilityLabel("Play \(episode.title)")
    }
}

private struct CastMember: View {
    let person: MediaTag
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        if let page = Person(person) {
            Button { app.router.push(.person(page)) } label: { face.contentShape(Rectangle()) }
                .multiplexPressStyle()
                .accessibilityHint("Shows what else they are in")
        } else {
            face
        }
    }

    private var face: some View {
        let size = theme.gap * 4.6
        return VStack(spacing: theme.gap / 3) {
            PersonAvatar(name: person.tag, url: photo(size: size), size: size)
            Text(person.tag)
                .font(theme.font(.overline).weight(.medium))
                .foregroundStyle(theme.palette.textPrimary.color)
            if let role = person.role, !role.isEmpty {
                Text(role)
                    .font(theme.fineFont)
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
        }
        .multilineTextAlignment(.center)
        .lineLimit(2)
        .frame(width: size * 1.45)
        .accessibilityElement(children: .combine)
    }

    /// Plex serves cast photos from its own CDN; the media server resizes them like any artwork.
    private func photo(size: CGFloat) -> URL? {
        app.artwork(person.thumb, width: size * displayScale, aspect: MultiplexTokens.Primitive.tileAlbum)
    }
}
#endif
