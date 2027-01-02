#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Tactile selectable row for track pickers and settings sheets: crisp SF Symbol `checkmark`,
/// optional clean metadata subtitle, and consistent `0.97` ease-out press feedback.
public struct MultiplexSheetRow<Leading: View>: View {
    let title: String
    let subtitle: String?
    let selected: Bool
    let unselectedSymbol: String?
    /// Around the words in a card, where the whole row can be pressed.
    let inset: CGFloat
    let action: () -> Void
    let leading: Leading
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    /// Rows read at arm's length on iPhone and iPad, and across the room on Apple TV.
    private static var isTouch: Bool {
        #if os(iOS)
        true
        #else
        false
        #endif
    }

    public init(
        title: String,
        subtitle: String? = nil,
        selected: Bool,
        unselectedSymbol: String? = nil,
        inset: CGFloat = 0,
        action: @escaping () -> Void,
        @ViewBuilder leading: () -> Leading
    ) {
        self.title = title
        self.subtitle = subtitle
        self.selected = selected
        self.unselectedSymbol = unselectedSymbol
        self.inset = inset
        self.action = action
        self.leading = leading()
    }

    public var body: some View {
        Button(action: action) {
            HStack(spacing: theme.gap / 2) {
                leading
                VStack(alignment: .leading, spacing: theme.gap / 4) {
                    Text(title)
                        .font(Self.isTouch ? theme.font(.caption) : theme.font(.body))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .lineLimit(2)
                    if let subtitle, !subtitle.isEmpty {
                        Text(subtitle)
                            .font(Self.isTouch ? theme.fineFont : theme.font(.caption))
                            .foregroundStyle(theme.palette.textSecondary.color)
                            .lineLimit(1)
                    }
                }
                Spacer(minLength: 0)
                if selected {
                    Image(systemName: "checkmark")
                        .font((Self.isTouch ? theme.font(.caption) : theme.font(.body)).weight(.semibold))
                        .foregroundStyle(theme.palette.accent.color)
                        .transition(.opacity)
                } else if let unselectedSymbol {
                    Image(systemName: unselectedSymbol)
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textTertiary.color)
                        .transition(.opacity)
                }
            }
            .padding(inset)
            .contentShape(Rectangle())
        }
        .multiplexPressStyle()
        .animation(
            reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexMotion.press,
            value: selected
        )
        .accessibilityAddTraits(selected ? .isSelected : AccessibilityTraits())
    }
}

extension MultiplexSheetRow where Leading == EmptyView {
    public init(title: String, subtitle: String? = nil, selected: Bool, inset: CGFloat = 0, action: @escaping () -> Void) {
        self.init(title: title, subtitle: subtitle, selected: selected, inset: inset, action: action) { EmptyView() }
    }
}
#endif
