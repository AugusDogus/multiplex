#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Live TV guide: channel column plus `epgSlotMinutes` slots with a now line.
public struct LiveTVView: View {
    let embedded: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    public init(embedded: Bool = false) {
        self.embedded = embedded
    }

    public var body: some View {
        if embedded {
            content
        } else {
            NavigationStack {
                content
            }
        }
    }

    private var content: some View {
        Group {
            if app.channels.isEmpty {
                Text("No Live TV tuner on \(app.server?.name ?? "this server"). Set up a DVR in Plex to watch live channels.")
                    .font(theme.font(.body))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .padding(theme.edgeInset)
            } else {
                TimelineView(.everyMinute) { context in
                    guide(now: context.date)
                }
            }
        }
        .navigationTitle(MediaKind.liveTV.label)
        .refreshable { await app.refreshGuide() }
        #if os(iOS)
        .toolbar {
            if !embedded {
                ToolbarItem(placement: .topBarLeading) {
                    MultiplexLogo(size: theme.size(.title))
                        .foregroundStyle(theme.palette.textPrimary.color)
                }
            }
            ToolbarItem(placement: .topBarTrailing) {
                ServerSwitcherMenu()
            }
        }
        #endif
    }

    private func guide(now: Date) -> some View {
        let slotMinutes = MultiplexTokens.Primitive.epgSlotMinutes
        let start = EpgGuide.windowStart(containing: now, slotMinutes: slotMinutes)
        let rowHeight = theme.vh(MultiplexTokens.Primitive.epgRowHeightVh)
        return GeometryReader { proxy in
            let channelWidth = proxy.size.width * CGFloat(MultiplexTokens.Primitive.epgChannelColumnPct / 100)
            let slotWidth = (proxy.size.width - channelWidth) / CGFloat(AppModel.guideSlots)
            let nowOffset = CGFloat(now.timeIntervalSince(start) / TimeInterval(slotMinutes * 60)) * slotWidth
            ScrollView {
                LazyVStack(alignment: .leading, spacing: theme.gap / 4) {
                    ForEach(app.channels) { channel in
                        HStack(spacing: 0) {
                            Button {
                                Task { await app.tune(channel) }
                            } label: {
                                Text([channel.vcn, channel.callSign ?? channel.title ?? channel.id].compactMap(\.self).joined(separator: " "))
                                    .font(theme.font(.caption))
                                    .lineLimit(2)
                                    .frame(width: channelWidth, height: rowHeight, alignment: .leading)
                            }
                            .buttonStyle(.plain)
                            .accessibilityLabel("Tune \(channel.displayName)")
                            ZStack(alignment: .leading) {
                                ForEach(EpgGuide.row(app.guide, channel: channel.id, start: start, slots: AppModel.guideSlots, slotMinutes: slotMinutes), id: \.airing.id) { cell in
                                    Button { app.play(cell.airing.item) } label: {
                                        Text(cell.airing.title)
                                            .font(theme.font(.caption))
                                            .lineLimit(1)
                                            .padding(.horizontal, theme.gap / 3)
                                            .frame(width: max(0, cell.spanSlots * slotWidth - theme.gap / 4), height: rowHeight, alignment: .leading)
                                            .background(
                                                cell.airing.onAir ? theme.palette.surface3.color : theme.palette.surface2.color,
                                                in: RoundedRectangle(cornerRadius: theme.tileRadius)
                                            )
                                    }
                                    .multiplexTileStyle()
                                    .offset(x: cell.startSlot * slotWidth)
                                    .disabled(!cell.airing.onAir)
                                }
                                Rectangle()
                                    .fill(theme.palette.live.color)
                                    .frame(width: CGFloat(MultiplexTokens.Primitive.epgNowLineWidthPx), height: rowHeight)
                                    .offset(x: nowOffset)
                                    .accessibilityHidden(true)
                            }
                            .frame(width: proxy.size.width - channelWidth, height: rowHeight, alignment: .leading)
                            .clipped()
                        }
                        #if os(tvOS)
                        .focusSection()
                        #endif
                    }
                }
                .padding(.horizontal, theme.edgeInset)
            }
        }
    }
}

/// Photo grid with drill-in albums and a full-screen lightbox.
public struct PhotosView: View {
    let embedded: Bool
    /// Only this photo library when set; every photo library otherwise.
    let sectionKey: String?
    let onOpenAlbum: ((MediaItem) -> Void)?
    @State private var path: [MediaItem] = []
    @State private var lightbox: MediaItem?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    public init(embedded: Bool = false, sectionKey: String? = nil, onOpenAlbum: ((MediaItem) -> Void)? = nil) {
        self.embedded = embedded
        self.sectionKey = sectionKey
        self.onOpenAlbum = onOpenAlbum
    }

    public var body: some View {
        Group {
            if embedded {
                photoContent
            } else {
                NavigationStack(path: $path) {
                    photoContent
                }
            }
        }
        .fullScreenCover(item: $lightbox) { photo in
            PhotoLightboxView(photo: photo) { lightbox = nil }
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
    }

    private var photoContent: some View {
        let libraries = app.libraries(of: .photos).filter { sectionKey == nil || $0.section.key == sectionKey }
        return PhotoGrid(items: libraries.flatMap(\.items), reveal: { reveal($0) })
            .navigationTitle(sectionKey == nil ? MediaKind.photos.label : (libraries.first?.section.title ?? MediaKind.photos.label))
            .navigationDestination(for: MediaItem.self) { album in
                AlbumGrid(album: album, reveal: { reveal($0) })
            }
            #if os(iOS)
            .toolbar {
                if !embedded {
                    ToolbarItem(placement: .topBarLeading) {
                        MultiplexLogo(size: theme.size(.title))
                            .foregroundStyle(theme.palette.textPrimary.color)
                    }
                }
                ToolbarItem(placement: .topBarTrailing) {
                    ServerSwitcherMenu()
                }
            }
            #endif
    }

    private func reveal(_ item: MediaItem) {
        if item.playable == .image {
            lightbox = item
        } else if let onOpenAlbum {
            onOpenAlbum(item)
        } else {
            path.append(item)
        }
    }
}

private struct AlbumGrid: View {
    let album: MediaItem
    let reveal: (MediaItem) -> Void
    @State private var items: [MediaItem] = []
    @Environment(AppModel.self) private var app

    var body: some View {
        PhotoGrid(items: items, reveal: reveal)
            .navigationTitle(album.title)
            .task(id: album.ratingKey) { items = await app.children(of: album) }
    }
}

/// Photo grid: two fixed columns on compact iPhones, fixed-width adaptive columns elsewhere, with
/// every tile sized to its column so 4:3 thumbnails never overlap neighbours.
private struct PhotoGrid: View {
    let items: [MediaItem]
    let reveal: (MediaItem) -> Void
    @Environment(\.multiplexTheme) private var theme
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    private static let compactColumns = 2

    var body: some View {
        let isCompact: Bool = {
            #if os(iOS)
            return horizontalSizeClass == .compact
            #else
            return false
            #endif
        }()
        let tileWidth = isCompact
            ? theme.compactGridWidth(columns: Self.compactColumns)
            : MultiplexTile.width(for: .photo, theme: theme) / 2
        let spacing = isCompact ? theme.compactGap : theme.gap
        let columns: [GridItem] = isCompact
            ? Array(repeating: GridItem(.fixed(tileWidth), spacing: spacing), count: Self.compactColumns)
            : [GridItem(.adaptive(minimum: tileWidth, maximum: tileWidth), spacing: spacing)]
        ScrollView {
            LazyVGrid(columns: columns, spacing: spacing) {
                ForEach(items) { item in
                    ItemTile(item: item, shape: .photo, width: tileWidth) { reveal(item) }
                }
            }
            .padding(theme.edgeInset)
        }
    }
}

struct PhotoLightboxView: View {
    let photo: MediaItem
    let close: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        GeometryReader { proxy in
            let aspect = proxy.size.width >= proxy.size.height
                ? MultiplexTokens.Primitive.lightboxWide
                : MultiplexTokens.Primitive.lightboxStandard
            AsyncImage(url: app.artwork(photo.firstPart?.part.key ?? photo.thumb, width: proxy.size.width * displayScale, aspect: aspect)) { image in
                image.resizable().scaledToFit()
            } placeholder: {
                ProgressView()
            }
            .frame(width: proxy.size.width, height: proxy.size.height)
        }
        .background(theme.palette.canvas.color.ignoresSafeArea())
        .overlay(alignment: .topTrailing) {
            Button("Close", systemImage: "xmark", action: close)
                .labelStyle(.iconOnly)
                .multiplexGlassButton()
                .padding(theme.edgeInset)
        }
        .accessibilityLabel(photo.title)
        #if os(tvOS)
        .onExitCommand(perform: close)
        #endif
    }
}
#endif
