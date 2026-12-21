#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Full TV show drill-down: show backdrop hero, season picker pills, and vertical episode list
/// with thumbnails, duration, progress bars, watched badges, Play and Watch Together actions.
public struct ShowDetailView: View {
    let show: MediaItem
    @State private var seasons: [MediaItem] = []
    @State private var selectedSeasonKey: String?
    @State private var episodesBySeason: [String: [MediaItem]] = [:]
    @State private var isLoadingSeasons = false
    @State private var isLoadingEpisodes = false
    @State private var heroContainerWidth: CGFloat = 0
    @State private var inviteItem: MediaItem?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    public init(show: MediaItem) {
        self.show = show
    }

    private var currentEpisodes: [MediaItem] {
        guard let selectedSeasonKey else { return [] }
        return episodesBySeason[selectedSeasonKey] ?? []
    }

    private var primaryEpisode: MediaItem? {
        currentEpisodes.first(where: { ($0.viewOffset ?? 0) > 0 })
            ?? currentEpisodes.first(where: { !$0.isWatched })
            ?? currentEpisodes.first
    }

    public var body: some View {
        ScrollView {
            LazyVStack(alignment: .leading, spacing: theme.gap) {
                showHero
                if isLoadingSeasons && seasons.isEmpty {
                    ProgressView()
                        .padding(theme.edgeInset)
                } else if !seasons.isEmpty {
                    seasonPicker
                    if isLoadingEpisodes && currentEpisodes.isEmpty {
                        ProgressView()
                            .padding(.horizontal, theme.edgeInset)
                    } else {
                        episodeList
                    }
                }
            }
            .padding(.bottom, theme.edgeInset)
        }
        .navigationTitle(show.title)
        .task(id: show.ratingKey) {
            await loadSeasons()
        }
        .multiplexSheet(isPresented: Binding(get: { inviteItem != nil }, set: { if !$0 { inviteItem = nil } })) {
            if let episode = inviteItem {
                WatchTogetherInviteSheet(item: episode, dismiss: { inviteItem = nil })
                    .environment(app)
            }
        }
    }

    private var showHero: some View {
        let isCompact: Bool = {
            #if os(iOS)
            return horizontalSizeClass == .compact
            #else
            return false
            #endif
        }()
        let heroHeight = theme.heroHeight(isCompact: isCompact)
        let aspect = MultiplexTokens.Primitive.heroBackdrop
        let effectiveWidth = heroContainerWidth > 0 ? heroContainerWidth : heroHeight * CGFloat(aspect.ratio)
        let pixelWidth = Int((effectiveWidth * displayScale).rounded())
        let pixelHeight = Int((heroHeight * displayScale).rounded())
        return MultiplexHero(
            title: show.title,
            overline: show.heroMetadataLine,
            summary: show.summary,
            backdrop: app.artwork(show.art ?? show.thumb, pixelWidth: pixelWidth, pixelHeight: pixelHeight)
        ) {
            if let episode = primaryEpisode {
                Button(playLabel(for: episode), systemImage: "play.fill") {
                    app.play(episode, episodeQueue: currentEpisodes)
                }
                .multiplexGlassButton(prominent: true)
                Button("Watch Together", systemImage: "person.2.fill") {
                    if app.friends.isEmpty {
                        Task { await app.room.start(watching: episode) }
                    } else {
                        inviteItem = episode
                    }
                }
                .multiplexGlassButton()
            }
        }
        .onGeometryChange(for: CGFloat.self) { proxy in
            proxy.size.width
        } action: { newWidth in
            if newWidth > 0 { heroContainerWidth = newWidth }
        }
    }

    private var seasonPicker: some View {
        ScrollView(.horizontal) {
            HStack(spacing: theme.gap / 2) {
                ForEach(seasons) { season in
                    let isSelected = season.ratingKey == selectedSeasonKey
                    Button {
                        Task { await selectSeason(season) }
                    } label: {
                        Text(season.title)
                            .font(theme.font(.caption).weight(.medium))
                            .foregroundStyle(isSelected ? theme.palette.onAccent.color : theme.palette.textPrimary.color)
                            .fixedSize(horizontal: true, vertical: false)
                            .padding(.horizontal, theme.gap * 0.85)
                            .padding(.vertical, theme.gap * 0.45)
                            .modifier(SeasonPillSurface(isSelected: isSelected))
                    }
                    .multiplexPressStyle()
                    .accessibilityAddTraits(isSelected ? AccessibilityTraits.isSelected : AccessibilityTraits())
                }
            }
            .padding(.vertical, theme.gap / 4)
            .scrollTargetLayout()
        }
        .scrollIndicators(.hidden)
        .scrollTargetBehavior(.viewAligned)
        .contentMargins(.horizontal, theme.edgeInset, for: .scrollContent)
        #if os(tvOS)
        .focusSection()
        #endif
    }

    private var episodeList: some View {
        LazyVStack(alignment: .leading, spacing: theme.gap) {
            ForEach(currentEpisodes) { episode in
                EpisodeRow(
                    episode: episode,
                    onPlay: { app.play(episode, episodeQueue: currentEpisodes) },
                    onWatchTogether: {
                        if app.friends.isEmpty {
                            Task { await app.room.start(watching: episode) }
                        } else {
                            inviteItem = episode
                        }
                    },
                    onToggleWatched: {
                        Task {
                            let target = !episode.isWatched
                            if await app.setWatched(target, for: episode), let selectedSeasonKey {
                                await loadEpisodes(for: selectedSeasonKey, force: true)
                            }
                        }
                    }
                )
            }
        }
        .padding(.horizontal, theme.edgeInset)
    }

    private func playLabel(for episode: MediaItem) -> String {
        let prefix = (episode.viewOffset ?? 0) > 0 ? "Resume" : "Play"
        if let season = episode.parentIndex, let number = episode.index {
            return "\(prefix) S\(season) E\(number)"
        }
        return prefix
    }

    private func loadSeasons() async {
        isLoadingSeasons = true
        defer { isLoadingSeasons = false }
        let loaded = await app.children(of: show)
        seasons = loaded
        if let first = loaded.first {
            await selectSeason(first)
        }
    }

    private func selectSeason(_ season: MediaItem) async {
        selectedSeasonKey = season.ratingKey
        await loadEpisodes(for: season.ratingKey, force: false)
    }

    private func loadEpisodes(for seasonKey: String, force: Bool) async {
        if !force, episodesBySeason[seasonKey] != nil { return }
        guard let season = seasons.first(where: { $0.ratingKey == seasonKey }) else { return }
        isLoadingEpisodes = true
        defer { isLoadingEpisodes = false }
        episodesBySeason[seasonKey] = await app.children(of: season)
    }
}

private struct SeasonPillSurface: ViewModifier {
    let isSelected: Bool
    @Environment(\.multiplexTheme) private var theme

    func body(content: Content) -> some View {
        if isSelected {
            content.background(theme.palette.accent.color, in: Capsule())
        } else {
            content.multiplexGlass(in: Capsule(), interactive: true)
        }
    }
}

private struct EpisodeRow: View {
    let episode: MediaItem
    let onPlay: () -> Void
    let onWatchTogether: () -> Void
    let onToggleWatched: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let thumbWidth = theme.posterWidth * 1.25
        let aspect = MultiplexTokens.Primitive.tileStill
        HStack(alignment: .top, spacing: theme.gap) {
            Button(action: onPlay) {
                episodeThumbnail(width: thumbWidth, aspect: aspect)
            }
            .multiplexTileStyle()
            .accessibilityLabel("Play \(episode.title)")

            VStack(alignment: .leading, spacing: theme.gap / 4) {
                HStack(spacing: theme.gap / 3) {
                    if let number = episode.index {
                        Text("E\(number)")
                            .font(theme.font(.overline).monospacedDigit())
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                    if let duration = DurationFormat.short(episode.duration) {
                        Text(duration)
                            .font(theme.font(.overline))
                            .foregroundStyle(theme.palette.textTertiary.color)
                    }
                    if episode.isWatched {
                        Label("Watched", systemImage: "checkmark.circle.fill")
                            .font(theme.font(.overline))
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                }
                Text(episode.title)
                    .font(theme.font(.body))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(2)
                if let summary = episode.summary, !summary.isEmpty {
                    Text(summary)
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .lineLimit(2)
                }
                HStack(spacing: theme.gap / 2) {
                    Button("Play", systemImage: "play.fill", action: onPlay)
                        .multiplexGlassButton(prominent: true)
                    Button("Watch Together", systemImage: "person.2.fill", action: onWatchTogether)
                        .labelStyle(.iconOnly)
                        .multiplexGlassButton()
                        .accessibilityLabel("Watch Together \(episode.title)")
                    DownloadActionButton(item: episode, iconOnly: true)
                    Button(
                        episode.isWatched ? "Mark Unwatched" : "Mark Watched",
                        systemImage: episode.isWatched ? "eye.slash" : "checkmark",
                        action: onToggleWatched
                    )
                    .labelStyle(.iconOnly)
                    .multiplexGlassButton()
                }
                .font(theme.font(.caption))
                .padding(.top, theme.gap / 4)
            }
            Spacer(minLength: 0)
        }
        .padding(theme.gap / 2)
        .background(theme.palette.surface1.color, in: RoundedRectangle(cornerRadius: theme.tileRadius))
    }

    private func episodeThumbnail(width: CGFloat, aspect: MultiplexAspect) -> some View {
        RoundedRectangle(cornerRadius: theme.tileRadius)
            .fill(theme.palette.surface3.color)
            .aspectRatio(CGFloat(aspect.ratio), contentMode: .fit)
            .overlay {
                AsyncImage(url: app.artwork(episode.thumb ?? episode.art ?? episode.grandparentArt, width: width * displayScale, aspect: aspect)) { image in
                    image.resizable().scaledToFill()
                } placeholder: {
                    Image(systemName: "play.fill")
                        .font(theme.font(.title))
                        .foregroundStyle(theme.palette.textTertiary.color)
                }
            }
            .overlay(alignment: .bottom) {
                if let progress = episode.progressFraction {
                    GeometryReader { proxy in
                        ZStack(alignment: .leading) {
                            Capsule().fill(theme.palette.surface4.color)
                            Capsule()
                                .fill(theme.palette.accent.color)
                                .frame(width: proxy.size.width * CGFloat(progress))
                        }
                    }
                    .frame(height: CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx))
                }
            }
            .overlay(alignment: .topTrailing) {
                if episode.isWatched {
                    Image(systemName: "checkmark.circle.fill")
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .padding(theme.gap / 4)
                        .background(theme.palette.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity), in: Circle())
                        .padding(theme.gap / 4)
                }
            }
            .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
            .frame(width: width)
    }
}
#endif
