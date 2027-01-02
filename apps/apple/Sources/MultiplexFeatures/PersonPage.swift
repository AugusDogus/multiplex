#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// One member of a cast: their picture, their name, and what they are in on this server.
struct PersonPage: View {
    let person: Person
    @State private var found = Loadable<Appearances>.loading
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let isCompact = CardLayout.isCompact(sizeClass)
        let grid = CardLayout.grid(for: .poster, theme: theme, isCompact: isCompact)
        ScrollView {
            VStack(alignment: .leading, spacing: theme.gap * 1.4) {
                header(photo: theme.gap * (isCompact ? 5.5 : 7))
                switch found {
                case .loading:
                    skeleton
                case let .failed(problem):
                    LoadFailure(problem: problem) { Task { found = await app.appearances(of: person) } } shapes: { skeleton }
                case let .loaded(found) where found.rows.isEmpty:
                    Text(person.nothing(on: app.server?.name))
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .padding(.horizontal, theme.edgeInset)
                case let .loaded(found):
                    ForEach(found.rows) { row in
                        VStack(alignment: .leading, spacing: theme.gap * 0.7) {
                            SectionTitle(row.title)
                            LazyVGrid(columns: grid.columns, alignment: .leading, spacing: theme.gap) {
                                ForEach(row.items) { ItemCard(item: $0, width: grid.width) }
                            }
                            .padding(.horizontal, theme.edgeInset)
                        }
                    }
                }
            }
            .padding(.vertical, theme.gap)
        }
        .refreshable {
            if let next = await app.appearances(of: person).value { found = .loaded(next) }
        }
        .navigationTitle("Cast & Crew")
        .navigationBarTitleDisplayMode(.inline)
        // Watched marks may have changed on a page opened from here. What is on screen stays meanwhile.
        .task(id: app.readings) {
            for source in AppModel.Source.order(isEmpty: found.value == nil) {
                let next = await app.appearances(of: person, from: source)
                if found.value == nil || next.value != nil { found = next }
            }
        }
    }

    /// The first library they are in, under its name.
    private var skeleton: some View {
        VStack(alignment: .leading, spacing: theme.gap * 0.7) {
            SkeletonLine(font: SectionTitle.font(theme, isCompact: CardLayout.isCompact(sizeClass)), width: theme.posterWidth)
                .padding(.horizontal, theme.edgeInset)
            SkeletonGrid()
        }
    }

    private func header(photo: CGFloat) -> some View {
        HStack(spacing: theme.gap) {
            PersonAvatar(
                name: person.name,
                url: app.artwork(person.thumb, width: photo * displayScale, aspect: MultiplexTokens.Primitive.tileAlbum),
                size: photo
            )
            Text(person.name)
                .font(theme.font(.display))
                .foregroundStyle(theme.palette.textPrimary.color)
                .minimumScaleFactor(0.6)
                .lineLimit(3)
                .accessibilityAddTraits(.isHeader)
        }
        .padding(.horizontal, theme.edgeInset)
    }
}
#endif
