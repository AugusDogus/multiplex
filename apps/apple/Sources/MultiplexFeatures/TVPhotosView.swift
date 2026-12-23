#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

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

/// Photo grid with every tile sized to its column, so 4:3 thumbnails never overlap neighbours.
private struct PhotoGrid: View {
    let items: [MediaItem]
    let reveal: (MediaItem) -> Void
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let tileWidth = MultiplexTile.width(for: .photo, theme: theme) / 2
        let spacing = theme.gap
        let columns = [GridItem(.adaptive(minimum: tileWidth, maximum: tileWidth), spacing: spacing)]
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
#endif
