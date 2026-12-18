#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Native sheet with Multiplex detents and radius. On iOS 26 the system sheet is already
/// Liquid Glass; an opaque surface is only supplied when the glass gate is closed.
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
                .presentationCornerRadius(theme.sheetRadius)
                .presentationDragIndicator(.visible)
                .modifier(OpaqueSheetBackground(
                    enabled: !MultiplexDesignTokens.Glass.isAvailable(on: theme.tier) || reduceTransparency,
                    color: theme.palette.surface1.color
                ))
                #endif
        }
    }
}

#if os(iOS)
private struct OpaqueSheetBackground: ViewModifier {
    let enabled: Bool
    let color: Color

    func body(content: Content) -> some View {
        if enabled { content.presentationBackground(color) } else { content }
    }
}
#endif

extension View {
    public func multiplexSheet<Sheet: View>(isPresented: Binding<Bool>, @ViewBuilder content: @escaping () -> Sheet) -> some View {
        modifier(MultiplexSheetModifier(isPresented: isPresented, sheet: content))
    }
}
#endif
