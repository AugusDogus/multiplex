#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Native sheet with Multiplex detents. On iOS 26 the system sheet is already Liquid Glass with
/// corners concentric to the display; an opaque surface with the token radius is only supplied
/// when the glass gate is closed.
private struct MultiplexSheetModifier<Sheet: View>: ViewModifier {
    @Binding var isPresented: Bool
    let sheet: () -> Sheet
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency

    func body(content: Content) -> some View {
        content.sheet(isPresented: $isPresented) {
            sheet()
                .environment(\.multiplexTheme, theme)
                #if os(iOS)
                .presentationDetents([.medium, .fraction(MultiplexTokens.Primitive.sheetMaxHeightPct / 100)])
                .presentationDragIndicator(.visible)
                .modifier(OpaqueSheetBackground(
                    enabled: !MultiplexDesignTokens.Glass.isAvailable(on: theme.tier) || reduceTransparency,
                    color: theme.palette.surface1.color,
                    cornerRadius: theme.sheetRadius
                ))
                #endif
        }
    }
}

#if os(iOS)
private struct OpaqueSheetBackground: ViewModifier {
    let enabled: Bool
    let color: Color
    let cornerRadius: CGFloat

    func body(content: Content) -> some View {
        if enabled {
            content
                .presentationBackground(color)
                .presentationCornerRadius(cornerRadius)
        } else {
            content
        }
    }
}
#endif

extension View {
    public func multiplexSheet<Sheet: View>(isPresented: Binding<Bool>, @ViewBuilder content: @escaping () -> Sheet) -> some View {
        modifier(MultiplexSheetModifier(isPresented: isPresented, sheet: content))
    }
}

/// Tactile selectable row for track pickers and settings sheets: crisp SF Symbol `checkmark`,
/// optional clean metadata subtitle, and consistent `0.97` ease-out press feedback.
public struct MultiplexSheetRow: View {
    let title: String
    let subtitle: String?
    let selected: Bool
    let unselectedSymbol: String?
    let action: () -> Void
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
        action: @escaping () -> Void
    ) {
        self.title = title
        self.subtitle = subtitle
        self.selected = selected
        self.unselectedSymbol = unselectedSymbol
        self.action = action
    }

    public var body: some View {
        Button(action: action) {
            HStack(spacing: theme.gap / 2) {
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
#endif
