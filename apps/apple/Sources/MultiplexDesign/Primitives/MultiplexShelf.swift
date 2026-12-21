#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Titled horizontal row of tiles. The last visible tile peeks so the row reads as scrollable;
/// focus stays inside the row on tvOS. An optional quiet subtitle (server name) and a chevron
/// header action jump straight into the full library section.
public struct MultiplexShelf<Item: Identifiable, Tile: View>: View {
    let title: String
    let subtitle: String?
    let items: [Item]
    let onSeeAll: (() -> Void)?
    let tile: (Item) -> Tile
    @Environment(\.multiplexTheme) private var theme
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    public init(
        _ title: String,
        subtitle: String? = nil,
        items: [Item],
        onSeeAll: (() -> Void)? = nil,
        @ViewBuilder tile: @escaping (Item) -> Tile
    ) {
        self.title = title
        self.subtitle = subtitle
        self.items = items
        self.onSeeAll = onSeeAll
        self.tile = tile
    }

    public var body: some View {
        let isCompact: Bool = {
            #if os(iOS)
            return horizontalSizeClass == .compact
            #else
            return false
            #endif
        }()
        let trailingPeek = isCompact
            ? 0
            : theme.posterWidth * CGFloat(MultiplexTokens.Primitive.shelfPeekFraction)
        VStack(alignment: .leading, spacing: isCompact ? theme.gap / 3 : theme.gap / 2) {
            header(isCompact: isCompact)
                .padding(.horizontal, theme.edgeInset)
            ScrollView(.horizontal) {
                LazyHStack(alignment: .top, spacing: isCompact ? theme.compactGap : theme.gap) {
                    ForEach(items) { item in tile(item) }
                }
                .padding(.vertical, isCompact ? theme.gap / 4 : CGFloat(MultiplexTokens.Focus.glowRadiusPx))
                .scrollTargetLayout()
            }
            .scrollIndicators(.hidden)
            .scrollClipDisabled()
            .scrollTargetBehavior(.viewAligned)
            .contentMargins(.leading, theme.edgeInset, for: .scrollContent)
            .contentMargins(.trailing, theme.edgeInset + trailingPeek, for: .scrollContent)
            #if os(tvOS)
            .focusSection()
            #endif
        }
    }

    @ViewBuilder
    private func header(isCompact: Bool) -> some View {
        if let onSeeAll {
            Button(action: onSeeAll) {
                headerLabel(isCompact: isCompact, showsChevron: true)
            }
            .multiplexPressStyle()
            .accessibilityHint("Opens all \(title)")
        } else {
            headerLabel(isCompact: isCompact, showsChevron: false)
        }
    }

    private func headerLabel(isCompact: Bool, showsChevron: Bool) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(alignment: .firstTextBaseline, spacing: theme.gap / 3) {
                Text(title)
                    .font(isCompact ? theme.font(.body).weight(.bold) : theme.font(.title))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(1)
                if showsChevron {
                    Image(systemName: "chevron.right")
                        .font(theme.font(.overline).weight(.semibold))
                        .foregroundStyle(theme.palette.textTertiary.color)
                }
            }
            if let subtitle, !subtitle.isEmpty {
                Text(subtitle)
                    .font(theme.font(.overline))
                    .foregroundStyle(theme.palette.textTertiary.color)
                    .lineLimit(1)
            }
        }
        .contentShape(Rectangle())
        .accessibilityElement(children: .combine)
        .accessibilityAddTraits(.isHeader)
    }
}
#endif
