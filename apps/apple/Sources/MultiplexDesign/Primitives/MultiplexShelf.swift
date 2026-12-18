#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Titled horizontal row of tiles. The last visible tile peeks by `shelfPeekFraction` so
/// the row reads as scrollable; focus stays inside the row on tvOS.
public struct MultiplexShelf<Item: Identifiable, Tile: View>: View {
    let title: String
    let items: [Item]
    let tile: (Item) -> Tile
    @Environment(\.multiplexTheme) private var theme

    public init(_ title: String, items: [Item], @ViewBuilder tile: @escaping (Item) -> Tile) {
        self.title = title
        self.items = items
        self.tile = tile
    }

    public var body: some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            Text(title)
                .font(theme.font(.title))
                .padding(.horizontal, theme.edgeInset)
                .accessibilityAddTraits(.isHeader)
            ScrollView(.horizontal) {
                LazyHStack(alignment: .top, spacing: theme.gap) {
                    ForEach(items) { item in tile(item) }
                }
                .padding(.horizontal, theme.edgeInset)
                .padding(.vertical, CGFloat(MultiplexTokens.Focus.glowRadiusPx))
                .scrollTargetLayout()
            }
            .scrollIndicators(.hidden)
            .scrollClipDisabled()
            .scrollTargetBehavior(.viewAligned)
            .contentMargins(.trailing, theme.posterWidth * CGFloat(MultiplexTokens.Primitive.shelfPeekFraction), for: .scrollContent)
            #if os(tvOS)
            .focusSection()
            #endif
        }
    }
}
#endif
