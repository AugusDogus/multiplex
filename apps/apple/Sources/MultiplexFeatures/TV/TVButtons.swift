#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The round buttons under a title block. The focused one fills with the accent and says its name;
/// the main one always does.
struct TVActionStyle: ButtonStyle {
    var isMain = false

    func makeBody(configuration: Configuration) -> some View { Look(configuration: configuration, isMain: isMain) }

    private struct Look: View {
        let configuration: Configuration
        let isMain: Bool
        @Environment(\.isFocused) private var isFocused
        @Environment(\.isEnabled) private var isEnabled
        @Environment(\.multiplexTheme) private var theme
        @Environment(\.accessibilityReduceMotion) private var reduceMotion

        var body: some View {
            configuration.label
                .labelStyle(ActionLabelStyle(showsTitle: isMain || isFocused))
                .font(theme.font(.caption).weight(.semibold))
                .foregroundStyle(isFocused ? theme.palette.onAccent.color : theme.palette.textPrimary.color)
                .frame(minWidth: TVFrame.action)
                .frame(height: TVFrame.action)
                .background(isFocused ? theme.palette.accent.color : theme.palette.textPrimary.color.opacity(0.14), in: Capsule())
                .scaleEffect(configuration.isPressed && !reduceMotion ? MultiplexMotion.pressScale : 1)
                .opacity(isEnabled ? 1 : MultiplexTokens.Primitive.sheetScrimOpacity)
                .animation(reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexTokens.Motion.lift(for: .tier2), value: isFocused)
        }
    }

    private struct ActionLabelStyle: LabelStyle {
        let showsTitle: Bool
        @Environment(\.multiplexTheme) private var theme

        func makeBody(configuration: Configuration) -> some View {
            HStack(spacing: theme.gap / 3) {
                configuration.icon
                if showsTitle { configuration.title.lineLimit(1).fixedSize() }
            }
            .padding(.horizontal, showsTitle ? theme.gap * 0.75 : 0)
            // Named by its title, shown or not, and never by its symbol: a checkmark says "Selected".
            .accessibilityElement(children: .ignore)
            .accessibilityLabel { _ in configuration.title }
        }
    }
}

/// Filters, sorts and other small choices above a grid.
struct TVChipStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View { Look(configuration: configuration) }

    private struct Look: View {
        let configuration: Configuration
        @Environment(\.isFocused) private var isFocused
        @Environment(\.multiplexTheme) private var theme

        var body: some View {
            configuration.label
                .font(theme.font(.overline).weight(.semibold))
                .foregroundStyle(isFocused ? theme.palette.onAccent.color : theme.palette.textPrimary.color)
                .lineLimit(1)
                .padding(.horizontal, theme.gap * 0.75)
                .frame(height: TVFrame.tabHeight)
                .background(isFocused ? theme.palette.accent.color : theme.palette.textPrimary.color.opacity(0.14), in: Capsule())
                .animation(MultiplexMotion.press, value: isFocused)
        }
    }
}

/// A full-width row in a side panel or list.
struct TVRowStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View { Look(configuration: configuration) }

    private struct Look: View {
        let configuration: Configuration
        @Environment(\.isFocused) private var isFocused
        @Environment(\.multiplexTheme) private var theme

        var body: some View {
            configuration.label
                .foregroundStyle(isFocused ? theme.palette.onAccent.color : theme.palette.textPrimary.color)
                .padding(.horizontal, theme.gap * 0.75)
                .frame(maxWidth: .infinity, minHeight: TVFrame.menuItem, alignment: .leading)
                .background(isFocused ? theme.palette.accent.color : .clear, in: RoundedRectangle(cornerRadius: theme.sheetRadius))
                .animation(MultiplexMotion.press, value: isFocused)
        }
    }
}

/// Play and Shuffle for something that holds others, then what else its page offers.
struct TVListActions<More: View>: View {
    let list: PlayList
    let isLoading: Bool
    /// Songs can be mixed, which the buttons say before the songs are here.
    var holdsSongs = false
    @ViewBuilder let more: () -> More
    /// What was pressed before the list was here.
    @State private var wanted: Wanted?
    @FocusState private var isPlayFocused: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        HStack(spacing: theme.gap / 2) {
            // It holds its place, and focus, while the list loads.
            if isLoading || list.first != nil {
                Button { press(.play) } label: {
                    Label { Text(list.playVerb) } icon: { if wanted == .play { ButtonSpinner() } else { Image(systemName: "play.fill") } }
                }
                .buttonStyle(TVActionStyle(isMain: true))
                .focused($isPlayFocused)
                .modifier(OffersFocus())
            }
            if !list.shuffles.isEmpty || isLoading && holdsSongs {
                Button { press(.shuffle) } label: {
                    Label { Text("Shuffle") } icon: { if wanted == .shuffle { ButtonSpinner() } else { Image(systemName: "shuffle") } }
                }
            }
            more()
        }
        .buttonStyle(TVActionStyle())
        .focusSection()
        .defaultFocus($isPlayFocused, true, priority: .userInitiated)
        .onChange(of: isLoading) { _, isLoading in
            if !isLoading, let wanted { start(wanted) }
        }
    }

    private enum Wanted { case play, shuffle }

    private func press(_ button: Wanted) { if isLoading, list.first == nil { wanted = button } else { start(button) } }

    private func start(_ button: Wanted) {
        wanted = nil
        app.play(list, shuffled: button == .shuffle)
    }
}

extension TVListActions where More == EmptyView {
    init(list: PlayList, isLoading: Bool, holdsSongs: Bool) {
        self.init(list: list, isLoading: isLoading, holdsSongs: holdsSongs) { EmptyView() }
    }
}

/// The actions under a movie's, episode's or show's title block.
struct TVItemActions: View {
    let item: MediaItem
    /// What Play starts: the item, or a show's next episode.
    let target: NextEpisode.Target?
    /// Whether `target` may still come.
    var isLoading = false
    var place = MediaMenu.Place.ownPage
    @State private var isSavingWatched = false
    /// Play was pressed before it was known what it starts.
    @State private var isPlayWanted = false
    @FocusState private var isPlayFocused: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        HStack(spacing: theme.gap / 2) {
            Button {
                if target == nil { isPlayWanted = isLoading } else { play() }
            } label: {
                Label { Text(playLabel) } icon: { if isPlayWanted { ButtonSpinner() } else { Image(systemName: "play.fill") } }
            }
            .onChange(of: target != nil) { _, isKnown in if isKnown, isPlayWanted { play() } }
            .onChange(of: isLoading) { _, isLoading in if !isLoading { isPlayWanted = false } }
            .buttonStyle(TVActionStyle(isMain: true))
            .focused($isPlayFocused)
            .modifier(OffersFocus())
            Button(WatchTogetherCopy.title, systemImage: "person.2.fill") { app.inviteToWatch(item) }
            if item.tracksWatchedState {
                Button { Task { await toggleWatched() } } label: {
                    Label {
                        Text(item.isWatched ? "Mark Unwatched" : "Mark Watched")
                    } icon: {
                        if isSavingWatched {
                            ProgressView()
                        } else {
                            Image(systemName: item.isWatched ? "checkmark.circle.fill" : "checkmark")
                        }
                    }
                }
            }
            if app.canWatchlist(item) {
                let isOn = app.isOnWatchlist(item)
                Button(isOn ? "Remove from Watchlist" : "Add to Watchlist", systemImage: isOn ? "bookmark.fill" : "bookmark") {
                    guard app.watchlistChangeInFlight == nil else { return }
                    Task { await app.toggleWatchlist(item) }
                }
            }
            let menu = MediaItemMenu(app: app, item: item, place: place)
            if !menu.isEmpty {
                Menu { menu } label: { Label("More", systemImage: "ellipsis") }
                    .accessibilityLabel("More actions")
            }
        }
        .buttonStyle(TVActionStyle())
        .focusSection()
        // Coming from a row of tiles lands on Play, not on whichever button is straight ahead.
        .defaultFocus($isPlayFocused, true, priority: .userInitiated)
    }

    private func play() {
        isPlayWanted = false
        if let target { app.play(target.episode, episodeQueue: target.season) }
    }

    private var playLabel: String {
        let verb = target?.episode.playVerb ?? "Play"
        guard item.type == "show" || item.type == "season", let code = target?.episode.episodeCode else { return verb }
        return "\(verb) \(code)"
    }

    /// Not disabled while saving: that would throw focus off the button.
    private func toggleWatched() async {
        guard !isSavingWatched else { return }
        isSavingWatched = true
        await app.setWatched(!item.isWatched, for: item)
        isSavingWatched = false
    }
}
#endif
