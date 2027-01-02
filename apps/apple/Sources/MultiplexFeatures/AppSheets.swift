#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The sheet the shell is presenting.
struct AppSheetView: View {
    let sheet: AppSheet
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        // Posters behind the system's glass make small text hard to read.
        page.presentationBackground(theme.palette.surface2.color)
    }

    @ViewBuilder private var page: some View {
        switch sheet {
        case .account: AccountDrawer()
        case .libraries: LibrarySwitcher()
        case let .continueWatching(item): ContinueWatchingDrawer(item: app.placed(item))
        case let .invite(item): InviteSheet(purpose: .newRoom(item), dismiss: close)
        case .roomInvite: InviteSheet(purpose: .activeRoom, dismiss: close)
        case let .info(item): MediaInfoSheet(item: item, dismiss: close)
        case let .playlist(item): AddToPlaylistSheet(item: item, dismiss: close)
        case .queue: MusicPlayer(dismiss: close).modifier(FittedDrawer())
        case .servers: ServerSheet(dismiss: close).modifier(FittedDrawer())
        }
    }

    private func close() { app.router.sheet = nil }
}

extension View {
    /// Heights a sheet rests at on iPhone. An iPad centers a form, where a part of its height only cuts lists short.
    fileprivate func phoneDetents(_ detents: Set<PresentationDetent>) -> some View {
        presentationDetents(UIDevice.current.userInterfaceIdiom == .pad ? [.large] : detents)
    }
}

/// A sheet exactly as tall as its content, scrolling only when that is taller than the screen.
private struct FittedDrawer: ViewModifier {
    @State private var height: CGFloat = 320
    @Environment(\.multiplexTheme) private var theme

    func body(content: Content) -> some View {
        ScrollView {
            content
                .padding(.top, theme.gap * 1.6)
                .padding(.bottom, theme.gap / 2)
                .onGeometryChange(for: CGFloat.self) { $0.size.height } action: { height = $0 }
        }
        .scrollBounceBehavior(.basedOnSize)
        .frame(idealHeight: height)
        .presentationDetents([.height(height)])
        // An iPad centers a form instead of using detents; it fits its content too.
        .presentationSizing(.form.fitted(horizontal: false, vertical: true))
        .presentationDragIndicator(.visible)
    }
}

/// Title, line of detail and close button over a sheet's content.
struct SheetHeader: View {
    let title: String
    let detail: String?
    let dismiss: () -> Void
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        HStack(alignment: .top, spacing: theme.gap) {
            VStack(alignment: .leading, spacing: theme.gap / 4) {
                Text(title)
                    .font(theme.font(.body).weight(.semibold))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .accessibilityAddTraits(.isHeader)
                if let detail {
                    Text(detail)
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
            }
            Spacer(minLength: 0)
            Button(action: dismiss) {
                Image(systemName: "xmark")
                    .font(theme.font(.overline).weight(.semibold))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .frame(width: theme.gap * 2.5, height: theme.gap * 2.5)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel("Close")
        }
        .padding(.leading, theme.gap * 1.2)
        .padding(.trailing, theme.gap / 2)
        .padding(.top, theme.gap * 1.3)
        .padding(.bottom, theme.gap / 2)
    }
}

// MARK: You

/// The account drawer: who is signed in, the places that belong to no tab, and the way to other profiles, servers and
/// settings, which open inside it. It keeps one size whatever is on it.
private struct AccountDrawer: View {
    @State private var path: [Page] = []
    @State private var isSigningOut = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    private enum Page: Hashable {
        case profiles, servers
        case pin(HomeUser)
        case settings(SettingsPlace)
    }

    var body: some View {
        NavigationStack(path: $path) {
            page { menu }
                .toolbar(.hidden, for: .navigationBar)
                .navigationDestination(for: Page.self) { next in
                    switch next {
                    case .profiles:
                        page { SettingsCard { HomeProfileRows { path.append(.pin($0)) } } }
                            .navigationTitle(AppleScreenCopy.switchProfile)
                    case .servers:
                        page { SettingsCard { ServerRows { app.router.sheet = nil } } }
                            .navigationTitle(AppleScreenCopy.server)
                    case let .pin(user):
                        // Nothing left to go back to once the other profile is open.
                        page { HomePinForm(user: user) { if !path.isEmpty { path.removeLast() } } }
                    case let .settings(place):
                        page { SettingsPlaceView(place: place) { path.append(.settings($0)) } back: { if !path.isEmpty { path.removeLast() } } }
                            .navigationTitle(place.title)
                    }
                }
        }
        .tint(theme.palette.textPrimary.color)
        .phoneDetents([.fraction(0.62), .large])
        .presentationSizing(.form)
        .presentationDragIndicator(.visible)
        .asksToSignOut($isSigningOut)
    }

    /// One page of the drawer, which scrolls when it is longer.
    private func page(@ViewBuilder content: () -> some View) -> some View {
        ScrollView {
            content()
                .padding(.horizontal, theme.gap * 1.2)
                .padding(.top, path.isEmpty ? theme.gap * 1.6 : theme.gap / 2)
                .padding(.bottom, theme.gap * 1.2)
        }
        .scrollBounceBehavior(.basedOnSize)
        .navigationBarTitleDisplayMode(.inline)
        .containerBackground(theme.palette.surface2.color, for: .navigation)
    }

    private var menu: some View {
        VStack(alignment: .leading, spacing: theme.gap) {
            account
            SettingsCard {
                if app.hasLiveTV {
                    Button { app.router.show(.liveTV) } label: { row(MediaKind.liveTV.label, MediaKind.liveTV.systemImage) }
                    SettingDivider()
                }
                Button { app.router.show(.downloads) } label: {
                    row(AppleScreenCopy.downloads, "arrow.down.circle", value: app.downloads.entries.isEmpty ? nil : "\(app.downloads.entries.count)")
                }
            }
            SettingsCard {
                if app.homeUsers.count > 1 {
                    Button { path = [.profiles] } label: {
                        row(AppleScreenCopy.switchProfile, "person.2", value: "\(app.homeUsers.count) profiles")
                    }
                    SettingDivider()
                }
                if app.servers.count > 1 {
                    Button { path = [.servers] } label: { row(AppleScreenCopy.server, "server.rack", value: app.server?.name) }
                    SettingDivider()
                }
                Button { path = [.settings(.all)] } label: { row(AppleScreenCopy.settings, "gearshape") }
            }
            SettingsCard {
                Button { isSigningOut = true } label: {
                    row(AppleScreenCopy.signOut, "rectangle.portrait.and.arrow.right", leads: false)
                }
            }
        }
        .multiplexPressStyle()
    }

    @ViewBuilder private var account: some View {
        let size = theme.gap * 2.8
        HStack(spacing: theme.gap * 0.7) {
            if let user = app.session?.user {
                PersonAvatar(name: user.title, url: app.profilePhoto(user.thumb), size: size)
                VStack(alignment: .leading, spacing: 0) {
                    Text(user.title)
                        .font(theme.font(.body).weight(.semibold))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .accessibilityAddTraits(.isHeader)
                    if user.hasPlexPass {
                        Text(user.plexPassLabel)
                            .font(theme.font(.overline))
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                }
                .lineLimit(1)
            } else {
                SkeletonBlock(width: size, height: size).clipShape(Circle())
                VStack(alignment: .leading, spacing: 0) {
                    SkeletonLine(font: theme.font(.body).weight(.semibold), width: theme.posterWidth * 0.8)
                    SkeletonLine(font: theme.font(.overline), width: theme.posterWidth)
                }
            }
        }
        .accessibilityElement(children: .combine)
    }

    private func row(_ title: String, _ symbol: String, value: String? = nil, leads: Bool = true) -> some View {
        // Very large words leave no room for two beside each other.
        let isLarge = theme.dynamicTypeSize.isAccessibilitySize
        let words = isLarge ? AnyLayout(VStackLayout(alignment: .leading, spacing: 0)) : AnyLayout(HStackLayout(spacing: theme.gap / 2))
        return HStack(spacing: theme.gap * 0.7) {
            Image(systemName: symbol)
                // It does not grow with the words, which need the room.
                .font(.system(size: theme.size(.caption)))
                .frame(width: theme.gap * 1.3)
                .accessibilityHidden(true)
            words {
                Text(title)
                    .font(theme.font(.caption))
                    .layoutPriority(1)
                if !isLarge { Spacer(minLength: 0) }
                if let value {
                    Text(value)
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
            }
            if isLarge { Spacer(minLength: 0) }
            if leads {
                Image(systemName: "chevron.right")
                    .font(theme.font(.overline).weight(.semibold))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .accessibilityHidden(true)
            }
        }
        .lineLimit(1)
        .foregroundStyle(theme.palette.textPrimary.color)
        .padding(.horizontal, theme.gap * 0.8)
        .padding(.vertical, theme.gap / 2)
        .frame(minHeight: theme.gap * 3)
        .contentShape(Rectangle())
        .accessibilityElement(children: .combine)
    }
}

// MARK: Library switcher

/// Pinned libraries, then every server's. Any of them can be pinned or unpinned in Plex here.
private struct LibrarySwitcher: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    private struct Pinned: Identifiable {
        let section: LibrarySection
        let server: VerifiedServer
        var id: String { "\(server.machineIdentifier):\(section.key)" }
    }

    var body: some View {
        let pinned = pinnedLibraries
        ScrollView {
            VStack(alignment: .leading, spacing: theme.gap) {
                // A pin Plex would not save is reported here, not behind the sheet.
                NoticeBanner()
                VStack(alignment: .leading, spacing: theme.gap / 4) {
                    Text("Pinned Libraries")
                        .font(theme.font(.body).weight(.semibold))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .accessibilityAddTraits(.isHeader)
                    Text(pinned.isEmpty ? "Pin a library below to keep it here." : "Quick access to the libraries you've pinned.")
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
                .padding(.horizontal, theme.gap / 2)
                VStack(spacing: 0) {
                    ForEach(pinned) { row($0.section, on: $0.server, showsServer: app.servers.count > 1) }
                }
                Divider()
                ForEach(app.serverLibraries) { libraries in
                    serverGroup(libraries)
                }
                group("On this device") {
                    LibraryRow(title: AppleScreenCopy.downloads, detail: nil, symbol: "arrow.down.circle", isCurrent: false) {
                        app.router.show(.downloads)
                    }
                }
            }
            .padding(.horizontal, theme.gap / 2)
            .padding(.top, theme.gap * 1.6)
            .padding(.bottom, theme.gap)
        }
        .phoneDetents([.medium, .large])
        .presentationDragIndicator(.visible)
    }

    private var pinnedLibraries: [Pinned] {
        app.pinnedSources.compactMap { pin in
            guard let ref = LibraryRef(pin: pin), let section = app.section(for: ref),
                  let server = app.servers.first(where: { $0.machineIdentifier == ref.server })
            else { return nil }
            return Pinned(section: section, server: server)
        }
    }

    @ViewBuilder private func serverGroup(_ libraries: ServerLibraries) -> some View {
        group(libraries.server.name) {
            switch libraries.load {
            case .loading:
                ProgressView()
                    .frame(maxWidth: .infinity, minHeight: 44)
                    .accessibilityLabel("Loading libraries on \(libraries.server.name)")
            case .failed where libraries.id == app.watch.away?.failure?.server?.id:
                // The page under this sheet says why.
                VStack(spacing: theme.gap / 3) {
                    ForEach(0..<3, id: \.self) { _ in SkeletonBlock(height: theme.gap * 2) }
                }
                .padding(.horizontal, theme.gap / 2)
                .modifier(SkeletonLabel())
            case .failed:
                HStack {
                    Text("\(libraries.server.name) does not answer. It may be off, or on a network this device cannot get to.")
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                    Spacer()
                    Button("Try Again", systemImage: "arrow.clockwise") { app.reloadLibraries(on: libraries.server) }
                        .labelStyle(.iconOnly)
                        .multiplexButton(shape: .circle)
                }
                .padding(.horizontal, theme.gap / 2)
            case .loaded:
                ForEach(libraries.sections) { row($0, on: libraries.server, showsServer: false) }
                if libraries.hasLiveTV {
                    let ref = LibraryRef.liveTV(server: libraries.id)
                    LibraryRow(
                        title: MediaKind.liveTV.label, detail: nil,
                        symbol: MediaKind.liveTV.systemImage, isCurrent: app.currentLibrary == ref
                    ) { app.openLibrary(ref) }
                }
            }
        }
    }

    private func group(_ title: String, @ViewBuilder rows: () -> some View) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(title)
                .font(theme.font(.overline).weight(.medium))
                .foregroundStyle(theme.palette.textSecondary.color)
                .padding(.horizontal, theme.gap / 2)
                .padding(.bottom, theme.gap / 4)
                .accessibilityAddTraits(.isHeader)
            rows()
        }
    }

    private func row(_ section: LibrarySection, on server: VerifiedServer, showsServer: Bool) -> some View {
        let ref = LibraryRef.section(server: server.machineIdentifier, key: section.key)
        let identity = PinnedSource.Identity.library(machineIdentifier: server.machineIdentifier, sectionKey: section.key)
        let isPinned = app.isPinned(section, on: server)
        return HStack(spacing: 0) {
            LibraryRow(
                title: section.title,
                detail: showsServer ? server.name : nil,
                symbol: MediaKind(sectionType: section.type)?.systemImage ?? "folder",
                isCurrent: app.currentLibrary == ref
            ) { app.openLibrary(ref) }
            Button {
                Task { await app.togglePin(section, on: server) }
            } label: {
                Group {
                    if app.pinChangeInFlight == identity {
                        ProgressView()
                    } else {
                        Image(systemName: isPinned ? "pin.slash" : "pin")
                    }
                }
                .font(theme.font(.overline))
                .foregroundStyle(theme.palette.textSecondary.color)
                .frame(width: 44, height: 44)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .disabled(app.pinChangeInFlight != nil)
            .accessibilityLabel(isPinned ? "Unpin \(section.title)" : "Pin \(section.title)")
        }
    }
}

private struct LibraryRow: View {
    let title: String
    let detail: String?
    let symbol: String
    let isCurrent: Bool
    let action: () -> Void
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Button(action: action) {
            HStack(spacing: theme.gap * 0.7) {
                Image(systemName: symbol)
                    .font(theme.font(.overline))
                    .frame(width: theme.gap * 1.3)
                Text(title)
                    .font(theme.font(.overline).weight(isCurrent ? .medium : .regular))
                Spacer(minLength: theme.gap / 2)
                if let detail {
                    Text(detail)
                        .font(theme.fineFont)
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
            }
            .lineLimit(1)
            .foregroundStyle(theme.palette.textPrimary.color)
            .padding(.horizontal, theme.gap / 2)
            .frame(minHeight: 44)
            .background(isCurrent ? theme.palette.surface4.color : .clear, in: RoundedRectangle(cornerRadius: theme.tileRadius))
            .contentShape(Rectangle())
        }
        .multiplexPressStyle()
        .accessibilityAddTraits(isCurrent ? .isSelected : [])
    }
}

// MARK: Continue Watching

/// What to do with a Continue Watching title: play on, start over, open it, or take it off.
private struct ContinueWatchingDrawer: View {
    let item: MediaItem
    @State private var isRemoving = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap) {
            summary
            if let progress = item.progressFraction { progressCard(progress) }
            if let text = item.summary, !text.isEmpty {
                Text(text)
                    .font(theme.font(.overline))
                    .lineSpacing(theme.gap / 4)
                    .lineLimit(3)
                    .foregroundStyle(theme.palette.textPrimary.color.opacity(0.8))
            }
            buttons
            if let source {
                Text(source)
                    .font(theme.fineFont)
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .frame(maxWidth: .infinity)
            }
        }
        .padding(.horizontal, theme.gap)
        .modifier(FittedDrawer())
    }

    private var summary: some View {
        let width = theme.gap * 4.2
        let aspect = MultiplexTile.Shape.poster.aspect
        return HStack(spacing: theme.gap) {
            theme.palette.surface3.color
                .frame(width: width, height: width / CGFloat(aspect.ratio))
                .overlay {
                    Picture(url: app.artwork(item.posterPath, width: width * displayScale, aspect: aspect)) { image in
                        image.resizable().scaledToFill()
                    } placeholder: {
                        Color.clear
                    }
                }
                .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
                .accessibilityHidden(true)
            VStack(alignment: .leading, spacing: theme.gap / 3) {
                FlowLayout(spacing: theme.gap / 3) {
                    ForEach(item.detailChips, id: \.self) { BadgeLabel(text: $0) }
                }
                Text(item.detailTitle)
                    .font(theme.font(.caption).weight(.semibold))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(3)
                if let subtitle = item.detailSubtitle {
                    Text(subtitle)
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textPrimary.color.opacity(0.8))
                        .lineLimit(2)
                }
                if let watched = item.lastWatchedLabel() {
                    Text(watched)
                        .font(theme.fineFont)
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .fixedSize(horizontal: false, vertical: true)
    }

    private func progressCard(_ progress: Double) -> some View {
        VStack(spacing: theme.gap / 2) {
            HStack {
                Text(item.timeLeft ?? "In progress").foregroundStyle(theme.palette.textPrimary.color)
                Spacer()
                Text("\(Int((progress * 100).rounded()))%")
                    .monospacedDigit()
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
            .font(theme.font(.overline).weight(.medium))
            ProgressView(value: progress)
                .tint(theme.palette.accent.color)
                .accessibilityHidden(true)
        }
        .padding(theme.gap * 0.7)
        .background(theme.palette.surface3.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity), in: RoundedRectangle(cornerRadius: theme.tileRadius))
    }

    private var buttons: some View {
        let hasProgress = item.progressFraction != nil
        return VStack(spacing: theme.gap * 0.6) {
            Button { leave { app.play(item) } } label: {
                Label(hasProgress ? "Resume" : "Play", systemImage: "play.fill").frame(maxWidth: .infinity)
            }
            .multiplexButton(prominent: true)
            .disabled(item.playable == nil)
            HStack(spacing: theme.gap * 0.6) {
                if hasProgress {
                    Button { leave { app.restart(item) } } label: {
                        Label("Start Over", systemImage: "arrow.counterclockwise").frame(maxWidth: .infinity)
                    }
                    .multiplexButton()
                    .disabled(item.playable == nil)
                }
                Button { leave { app.open(item) } } label: {
                    Label("Details", systemImage: "info.circle").frame(maxWidth: .infinity)
                }
                .multiplexButton()
            }
            Button {
                isRemoving = true
                Task {
                    if await app.removeFromContinueWatching(item) { app.router.sheet = nil }
                    isRemoving = false
                }
            } label: {
                HStack(spacing: theme.gap / 2) {
                    if isRemoving { ProgressView() }
                    Text("Remove from Continue Watching")
                }
                .frame(maxWidth: .infinity, minHeight: 44)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .foregroundStyle(theme.palette.textPrimary.color)
            .disabled(isRemoving)
        }
        .font(theme.font(.caption).weight(.medium))
    }

    private var source: String? {
        let library = item.librarySectionTitle ?? app.libraryRef(for: item).flatMap { app.section(for: $0)?.title }
        let parts = [library, app.server?.name].compactMap { $0 }
        return parts.isEmpty ? nil : parts.joined(separator: " · ")
    }

    private func leave(_ then: () -> Void) {
        app.router.sheet = nil
        then()
    }
}

// MARK: Get Info

/// Everything Plex knows about an item's media: versions, files and every stream.
private struct MediaInfoSheet: View {
    let item: MediaItem
    let dismiss: () -> Void
    @State private var full: MediaItem?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            SheetHeader(title: "Get Info", detail: item.title, dismiss: dismiss)
            Divider()
            ScrollView {
                VStack(alignment: .leading, spacing: theme.gap * 1.3) {
                    let versions = (full ?? item).versions
                    if versions.isEmpty {
                        Text("No media information is available for this item.")
                            .font(theme.font(.overline))
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                    ForEach(versions) { version in
                        VStack(alignment: .leading, spacing: theme.gap * 0.7) {
                            Text(version.label)
                                .font(theme.font(.overline).weight(.semibold))
                                .foregroundStyle(theme.palette.textPrimary.color)
                                .accessibilityAddTraits(.isHeader)
                            FactGrid(facts: version.facts)
                            ForEach(version.files) { file(for: $0) }
                        }
                    }
                }
                .padding(theme.gap * 1.2)
            }
        }
        .phoneDetents([.fraction(MultiplexTokens.Primitive.sheetMaxHeightPct / 100)])
        .task { full = await app.metadata(for: item.ratingKey) }
    }

    private func file(for file: MediaVersion.File) -> some View {
        VStack(alignment: .leading, spacing: theme.gap * 0.7) {
            if let path = file.path {
                Label(path, systemImage: "doc")
                    .font(theme.font(.overline))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .textSelection(.enabled)
            }
            FactGrid(facts: file.facts)
            ForEach(file.groups) { group in
                PageCard { if group.folds { FoldedTracks(group: group) } else { ForEach(group.tracks) { TrackFacts(track: $0) } } }
            }
        }
    }
}

/// The tracks of one kind as a line that opens.
private struct FoldedTracks: View {
    let group: MediaVersion.TrackGroup
    @State private var isOpen = false
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        DisclosureGroup(isExpanded: $isOpen) {
            LazyVStack(alignment: .leading, spacing: theme.gap) { ForEach(group.tracks) { TrackFacts(track: $0) } }
                .padding(.top, theme.gap)
        } label: {
            HStack(spacing: theme.gap / 2) {
                Text(group.kind.rawValue).foregroundStyle(theme.palette.textPrimary.color)
                Spacer(minLength: 0)
                Text(group.summary).foregroundStyle(theme.palette.textSecondary.color)
            }
            .font(theme.font(.caption).weight(.medium))
            .contentShape(Rectangle())
        }
        .tint(theme.palette.textSecondary.color)
    }
}

private struct TrackFacts: View {
    let track: MediaVersion.Track
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            HStack(spacing: theme.gap / 2) {
                BadgeLabel(text: track.kind)
                Text(track.title)
                    .font(theme.font(.overline).weight(.medium))
                    .foregroundStyle(theme.palette.textPrimary.color)
            }
            FactGrid(facts: track.facts)
        }
    }
}

private struct FactGrid: View {
    let facts: [MediaFact]
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        LazyVGrid(
            columns: Array(repeating: GridItem(.flexible(), spacing: theme.gap, alignment: .topLeading), count: 2),
            alignment: .leading,
            spacing: theme.gap / 2
        ) {
            ForEach(facts) { fact in
                VStack(alignment: .leading, spacing: 0) {
                    Text(fact.label)
                        .font(theme.fineFont)
                        .foregroundStyle(theme.palette.textSecondary.color)
                    Text(fact.value)
                        .font(theme.font(.overline).weight(.medium))
                        .foregroundStyle(theme.palette.textPrimary.color)
                }
                .accessibilityElement(children: .combine)
            }
        }
    }
}

// MARK: Playlists

/// Adds an item to a new playlist or an existing one of its kind.
private struct AddToPlaylistSheet: View {
    let item: MediaItem
    let dismiss: () -> Void
    @State private var newTitle = ""
    /// The playlist being saved to; `new` while creating one.
    @State private var saving: Saving?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    private enum Saving: Equatable {
        case new
        case existing(String)
    }

    var body: some View {
        let playlists = (PlexPlaylist.kind(for: item).map { app.playlists(of: $0) } ?? []).filter { !$0.smart }
        let title = newTitle.trimmingCharacters(in: .whitespacesAndNewlines)
        VStack(alignment: .leading, spacing: theme.gap * 0.7) {
            VStack(alignment: .leading, spacing: theme.gap / 4) {
                Text("Add to Playlist")
                    .font(theme.font(.body).weight(.semibold))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .accessibilityAddTraits(.isHeader)
                Text(item.title)
                    .font(theme.font(.overline))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .lineLimit(1)
            }
            HStack(spacing: theme.gap / 2) {
                TextField("New playlist name", text: $newTitle)
                    .font(theme.font(.caption))
                    .submitLabel(.done)
                    .padding(.horizontal, theme.gap * 0.7)
                    .frame(minHeight: 44)
                    .background(theme.palette.surface3.color, in: RoundedRectangle(cornerRadius: theme.tileRadius))
                Button {
                    save(.new) { await app.createPlaylist(titled: title, with: item) }
                } label: {
                    if saving == .new { ProgressView() } else { Label("Create", systemImage: "plus") }
                }
                .font(theme.font(.caption))
                .multiplexButton(prominent: true)
                .disabled(title.isEmpty || saving != nil)
                .opacity(title.isEmpty ? MultiplexTokens.Primitive.sheetScrimOpacity : 1)
            }
            VStack(spacing: 0) {
                ForEach(playlists) { playlist in
                    Button {
                        save(.existing(playlist.id)) { await app.add(item, to: playlist) }
                    } label: {
                        HStack(spacing: theme.gap * 0.7) {
                            Image(systemName: "text.badge.plus")
                            Text(playlist.title)
                                .foregroundStyle(theme.palette.textPrimary.color)
                                .frame(maxWidth: .infinity, alignment: .leading)
                            if saving == .existing(playlist.id) {
                                ProgressView()
                            } else if let count = playlist.leafCount {
                                Text(MediaFormat.itemCount(count)).font(theme.fineFont)
                            }
                        }
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .lineLimit(1)
                        .frame(minHeight: 44)
                        .contentShape(Rectangle())
                    }
                    .multiplexPressStyle()
                    .disabled(saving != nil)
                }
            }
        }
        .padding(.horizontal, theme.gap * 1.2)
        .modifier(FittedDrawer())
    }

    /// Closes on success; a failure closes too, since its notice shows on the page behind.
    private func save(_ target: Saving, _ work: @escaping () async -> Bool) {
        saving = target
        Task {
            _ = await work()
            dismiss()
        }
    }
}

// MARK: Watch Together invites

/// Picks Plex friends for a new room, or to invite to the one that is open.
struct InviteSheet: View {
    enum Purpose {
        case newRoom(MediaItem)
        /// A room for what the player shows, which goes on meanwhile.
        case playing(MediaItem)
        case activeRoom
    }

    let purpose: Purpose
    let dismiss: () -> Void
    @State private var selected: Set<Int> = []
    @State private var isSending = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            SheetHeader(title: WatchTogetherCopy.title, detail: detail, dismiss: dismiss)
            ScrollView {
                VStack(alignment: .leading, spacing: theme.gap * 0.7) {
                    selectionSummary
                    Text("Friends and Accounts with Library Access")
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                    if friends.isEmpty {
                        Text(app.friends.isEmpty ? WatchTogetherCopy.noFriends : "All your friends are already in this room.")
                            .font(theme.font(.overline))
                            .foregroundStyle(theme.palette.textSecondary.color)
                            .padding(.vertical, theme.gap)
                    }
                    ForEach(friends) { row($0) }
                }
                .padding(.horizontal, theme.gap * 1.2)
                .padding(.bottom, theme.gap)
            }
            Divider()
            footer
        }
        .phoneDetents([.fraction(0.72), .large])
        .presentationDragIndicator(.hidden)
        .interactiveDismissDisabled(isSending)
    }

    private var friends: [PlexFriend] {
        guard case .activeRoom = purpose else { return app.friends }
        let present = Set(app.room.room?.users.map(\.id) ?? [])
        return app.friends.filter { !present.contains($0.id) }
    }

    private var detail: String {
        let title = switch purpose {
        case let .newRoom(item), let .playing(item): item.title
        case .activeRoom: app.room.room?.title ?? "this room"
        }
        return "Choose who can join the synchronized session for \(title)."
    }

    private var selectionSummary: some View {
        HStack(spacing: theme.gap / 2) {
            if selected.isEmpty {
                Text("Select friends below to invite them.")
                    .foregroundStyle(theme.palette.textSecondary.color)
            } else {
                Text(selected.count == 1 ? "1 friend selected" : "\(selected.count) friends selected")
                    .foregroundStyle(theme.palette.textPrimary.color)
                Spacer()
                Button("Clear") { selected = [] }
                    .buttonStyle(.plain)
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
        }
        .font(theme.font(.overline).weight(.medium))
        .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading)
        .padding(.horizontal, theme.gap * 0.7)
        .background(theme.palette.surface3.color, in: RoundedRectangle(cornerRadius: theme.tileRadius))
    }

    private func row(_ friend: PlexFriend) -> some View {
        let isSelected = selected.contains(friend.id)
        return Button {
            if isSelected { selected.remove(friend.id) } else { selected.insert(friend.id) }
        } label: {
            HStack(spacing: theme.gap * 0.7) {
                PersonAvatar(name: friend.displayName, url: app.profilePhoto(friend.thumb), size: theme.gap * 2.1)
                VStack(alignment: .leading, spacing: 0) {
                    Text(friend.displayName)
                        .font(theme.font(.overline).weight(.medium))
                        .foregroundStyle(theme.palette.textPrimary.color)
                    if let username = friend.username, username != friend.displayName {
                        Text(username)
                            .font(theme.fineFont)
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                }
                .lineLimit(1)
                Spacer(minLength: 0)
                Image(systemName: isSelected ? "checkmark.circle.fill" : "circle")
                    .font(theme.font(.body))
                    .foregroundStyle(isSelected ? theme.palette.accent.color : theme.palette.textTertiary.color)
            }
            .padding(.horizontal, theme.gap / 2)
            .frame(minHeight: theme.gap * 3)
            .background(isSelected ? theme.palette.surface3.color : .clear, in: RoundedRectangle(cornerRadius: theme.tileRadius))
            .contentShape(Rectangle())
        }
        .multiplexPressStyle()
        .disabled(isSending)
        .accessibilityAddTraits(isSelected ? .isSelected : [])
    }

    private var footer: some View {
        VStack(spacing: theme.gap / 2) {
            Button(action: send) {
                HStack(spacing: theme.gap / 2) {
                    if isSending { ProgressView().tint(theme.palette.onAccent.color) }
                    Text(confirmTitle)
                }
                .frame(maxWidth: .infinity)
            }
            .multiplexButton(prominent: true)
            .disabled(isSending || needsSelection)
            .opacity(needsSelection ? MultiplexTokens.Primitive.sheetScrimOpacity : 1)
            Button(action: dismiss) { Text("Cancel").frame(maxWidth: .infinity) }
                .multiplexButton()
                .disabled(isSending)
        }
        .font(theme.font(.caption).weight(.medium))
        .padding(.horizontal, theme.gap * 1.2)
        .padding(.vertical, theme.gap * 0.7)
    }

    private var confirmTitle: String {
        if case .activeRoom = purpose { return WatchTogetherCopy.sendInvites(count: selected.count) }
        return WatchTogetherCopy.createRoom(inviting: selected.count)
    }

    /// A new room can start empty; inviting nobody to an open one does nothing.
    private var needsSelection: Bool {
        if case .activeRoom = purpose { return selected.isEmpty }
        return false
    }

    /// The lobby, or the player that goes on, replaces the sheet once the room is open. A failure shows behind it.
    private func send() {
        isSending = true
        let invited = selected.sorted()
        Task {
            switch purpose {
            case let .newRoom(item): await app.room.start(watching: item, invite: invited)
            case .playing: await app.room.goOnTogether(inviting: invited)
            case .activeRoom: _ = await app.room.invite(invited)
            }
            dismiss()
        }
    }
}
#endif
