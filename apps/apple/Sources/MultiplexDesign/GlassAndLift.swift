#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// What sits behind chrome right now. Liquid Glass samples the pixels beneath it, which
/// mis-tone-maps HDR video, so glass is withdrawn whenever chrome floats over HDR playback.
public enum ChromeBackdrop: Sendable, Equatable {
    case content
    case sdrVideo
    case hdrVideo
}

extension EnvironmentValues {
    @Entry public var chromeBackdrop: ChromeBackdrop = .content
}

/// The one place Multiplex decides between Liquid Glass and an opaque surface. The tier gate
/// is the generated `Glass.isAvailable(on:)`; glass is for controls and chrome only.
private struct MultiplexGlass<S: Shape>: ViewModifier {
    let shape: S
    let interactive: Bool
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.chromeBackdrop) private var backdrop
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency

    static func usesGlass(tier: MultiplexTier, backdrop: ChromeBackdrop, reduceTransparency: Bool) -> Bool {
        MultiplexDesignTokens.Glass.isAvailable(on: tier) && backdrop != .hdrVideo && !reduceTransparency
    }

    func body(content: Content) -> some View {
        if Self.usesGlass(tier: theme.tier, backdrop: backdrop, reduceTransparency: reduceTransparency) {
            let glass: SwiftUI.Glass = interactive ? .regular.interactive() : .regular
            content.glassEffect(glass, in: shape)
        } else {
            content.background(theme.palette.surface2.color, in: shape)
        }
    }
}

/// Shared motion constants and curves derived strictly from `MultiplexTokens`.
public enum MultiplexMotion {
    /// Tactile press scale (`0.97`), derived symmetrically from `MultiplexTokens.Focus.hoverScale`.
    public static let pressScale: CGFloat = 1 - CGFloat((MultiplexTokens.Focus.hoverScale - 1) * 0.75)

    /// Entry/exit scale (`0.95`) so toasts and pills never animate from `scale(0)`.
    public static let subtleEntryScale: CGFloat = 1 - CGFloat((MultiplexTokens.Focus.hoverScale - 1) * 1.25)

    /// Crisp custom ease-out at `liftMs` (160ms) for tactile press feedback. Zero `easeIn`.
    public static var press: Animation {
        let e = MultiplexTokens.Motion.easing
        return .timingCurve(e.x1, e.y1, e.x2, e.y2, duration: Double(MultiplexTokens.Motion.liftMs) / 1000)
    }

    /// Crisp custom ease-out at `sheetMs` (220ms) for floating bars, headers, and toasts.
    public static var transition: Animation {
        let e = MultiplexTokens.Motion.easing
        return .timingCurve(e.x1, e.y1, e.x2, e.y2, duration: Double(MultiplexTokens.Motion.sheetMs) / 1000)
    }

    /// Gentle opacity-only ease-out curve used when `accessibilityReduceMotion` is enabled.
    public static func reducedMotionFade(ms: Int = MultiplexTokens.Motion.liftMs) -> Animation {
        .easeOut(duration: Double(ms) / 1000)
    }
}

/// Consistent tactile press-scale style (`0.97` on press with crisp ease-out) for chips, pills,
/// transport controls, and sheet rows. Drops scale motion when `accessibilityReduceMotion` is on.
public struct MultiplexPressButtonStyle: ButtonStyle {
    public init() {}

    public func makeBody(configuration: Configuration) -> some View {
        PressBody(configuration: configuration)
    }

    private struct PressBody: View {
        let configuration: Configuration
        @Environment(\.multiplexTheme) private var theme
        @Environment(\.accessibilityReduceMotion) private var reduceMotion

        var body: some View {
            configuration.label
                .scaleEffect(configuration.isPressed && !reduceMotion ? MultiplexMotion.pressScale : 1)
                .opacity(configuration.isPressed ? theme.palette.textSecondary.alpha : 1)
                .animation(
                    reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexMotion.press,
                    value: configuration.isPressed
                )
        }
    }
}

/// Outline of a glass button: a capsule around its label, or a circle for a lone icon.
public enum MultiplexGlassButtonShape: Sendable {
    case capsule
    case circle
}

/// Sizes its content to a square as large as the content's longest side, so a capsule surface
/// drawn around it is a true circle.
private struct SquareLayout: Layout {
    let minSide: CGFloat

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        let side = subviews.reduce(minSide) { longest, subview in
            let size = subview.sizeThatFits(.unspecified)
            return max(longest, size.width, size.height)
        }
        return CGSize(width: side, height: side)
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        for subview in subviews {
            subview.place(at: CGPoint(x: bounds.midX, y: bounds.midY), anchor: .center, proposal: .unspecified)
        }
    }
}

/// Tactile glass/prominent capsule button style used across hero CTAs and chrome controls.
/// Honors the Liquid Glass tier gate, HDR backdrop withdrawal, destructive role tinting,
/// tvOS focus lift, and `accessibilityReduceMotion`.
public struct MultiplexGlassButtonStyle: ButtonStyle {
    #if os(iOS)
    /// Apple's minimum touch target; every glass button is at least this tall.
    public static let minHeight: CGFloat = 44
    #else
    /// tvOS buttons are focused, not touched, so their label sets the height.
    public static let minHeight: CGFloat = 0
    #endif

    let prominent: Bool
    let shape: MultiplexGlassButtonShape

    public init(prominent: Bool = false, shape: MultiplexGlassButtonShape = .capsule) {
        self.prominent = prominent
        self.shape = shape
    }

    public func makeBody(configuration: Configuration) -> some View {
        GlassButtonBody(configuration: configuration, prominent: prominent, shape: shape)
    }

    private struct GlassButtonBody: View {
        let configuration: Configuration
        let prominent: Bool
        let shape: MultiplexGlassButtonShape
        @Environment(\.multiplexTheme) private var theme
        @Environment(\.chromeBackdrop) private var backdrop
        @Environment(\.accessibilityReduceTransparency) private var reduceTransparency
        @Environment(\.accessibilityReduceMotion) private var reduceMotion
        @Environment(\.isFocused) private var isFocused

        private var foregroundColor: Color {
            if prominent {
                return theme.palette.onAccent.color
            }
            if configuration.role == .destructive {
                return theme.palette.live.color
            }
            return theme.palette.textPrimary.color
        }

        private var scale: CGFloat {
            if reduceMotion { return 1 }
            if configuration.isPressed { return MultiplexMotion.pressScale }
            #if os(tvOS)
            if isFocused { return CGFloat(MultiplexTokens.Focus.scale) }
            #endif
            return 1
        }

        var body: some View {
            let usesGlass = MultiplexGlass<Capsule>.usesGlass(
                tier: theme.tier,
                backdrop: backdrop,
                reduceTransparency: reduceTransparency
            )

            sizedLabel
                .foregroundStyle(foregroundColor)
                .modifier(GlassButtonSurface(prominent: prominent, usesGlass: usesGlass))
                .overlay {
                    #if os(tvOS)
                    Capsule()
                        .strokeBorder(
                            MultiplexTokens.Focus.outlineColor.color,
                            lineWidth: isFocused ? CGFloat(MultiplexTokens.Focus.outlineWidthPx) : 0
                        )
                    #endif
                }
                .scaleEffect(scale)
                .opacity(configuration.isPressed ? theme.palette.textSecondary.alpha : 1)
                .animation(
                    reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexMotion.press,
                    value: configuration.isPressed
                )
                .animation(
                    reduceMotion ? nil : MultiplexTokens.Motion.lift(for: theme.tier),
                    value: isFocused
                )
        }

        @ViewBuilder private var sizedLabel: some View {
            let verticalPad = theme.gap * 0.5
            switch shape {
            case .capsule:
                configuration.label
                    .padding(.horizontal, theme.gap * 0.9)
                    .padding(.vertical, verticalPad)
                    .frame(minHeight: MultiplexGlassButtonStyle.minHeight)
            case .circle:
                // The hidden line of text keeps the circle as tall as the capsules beside it.
                SquareLayout(minSide: MultiplexGlassButtonStyle.minHeight) {
                    ZStack {
                        Text(verbatim: "M").hidden()
                        configuration.label
                    }
                    .padding(.vertical, verticalPad)
                }
            }
        }
    }

    private struct GlassButtonSurface: ViewModifier {
        let prominent: Bool
        let usesGlass: Bool
        @Environment(\.multiplexTheme) private var theme

        func body(content: Content) -> some View {
            if prominent {
                content.background(theme.palette.accent.color, in: Capsule())
            } else if usesGlass {
                content
                    .glassEffect(.regular.interactive(), in: Capsule())
                    .overlay { hairline }
            } else {
                content
                    .background(theme.palette.surface2.color, in: Capsule())
                    .overlay { hairline }
            }
        }

        /// Keeps quiet buttons defined on white light-mode surfaces.
        private var hairline: some View {
            Capsule()
                .strokeBorder(theme.hairlineColor, lineWidth: CGFloat(theme.capabilities.minStrokePx))
                .allowsHitTesting(false)
        }
    }
}

private struct MultiplexGlassButton: ViewModifier {
    let prominent: Bool
    let shape: MultiplexGlassButtonShape

    func body(content: Content) -> some View {
        content.buttonStyle(MultiplexGlassButtonStyle(prominent: prominent, shape: shape))
    }
}

extension View {
    /// Liquid Glass chrome behind this view when the tier allows it, otherwise `surface2`.
    public func multiplexGlass<S: Shape>(in shape: S, interactive: Bool = false) -> some View {
        modifier(MultiplexGlass(shape: shape, interactive: interactive))
    }

    /// Native glass button style behind the same gate as `multiplexGlass`, with consistent
    /// `0.97` tactile press feedback and crisp ease-out motion. Icon-only buttons use `.circle`.
    public func multiplexGlassButton(prominent: Bool = false, shape: MultiplexGlassButtonShape = .capsule) -> some View {
        modifier(MultiplexGlassButton(prominent: prominent, shape: shape))
    }

    /// Consistent `0.97` press-scale button style for chips, pills, and sheet rows.
    public func multiplexPressStyle() -> some View {
        buttonStyle(MultiplexPressButtonStyle())
    }

    /// Lift: token focus/hover scale, outline and glow. Reduced motion keeps the outline and
    /// drops the scale and spring.
    public func multiplexLift(cornerRadius: CGFloat, isActive: Bool) -> some View {
        modifier(Lift(cornerRadius: cornerRadius, isFocused: isActive))
    }
}

private struct Lift: ViewModifier {
    let cornerRadius: CGFloat
    let isFocused: Bool
    @State private var isHovered = false
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    func body(content: Content) -> some View {
        let lifted = isFocused || isHovered
        let target = isFocused ? MultiplexTokens.Focus.scale : (isHovered ? MultiplexTokens.Focus.hoverScale : 1)
        content
            .scaleEffect(reduceMotion ? 1 : CGFloat(target))
            .overlay {
                RoundedRectangle(cornerRadius: cornerRadius)
                    .strokeBorder(MultiplexTokens.Focus.outlineColor.color, lineWidth: lifted ? CGFloat(MultiplexTokens.Focus.outlineWidthPx) : 0)
            }
            .shadow(
                color: lifted && theme.capabilities.shadows ? MultiplexTokens.Focus.glowColor.color : .clear,
                radius: CGFloat(MultiplexTokens.Focus.glowRadiusPx)
            )
            .animation(reduceMotion ? nil : MultiplexTokens.Motion.lift(for: theme.tier), value: lifted)
            #if os(iOS)
            .onHover { isHovered = $0 }
            #endif
    }
}

/// Tile button style. tvOS uses the system card style (focus lift, parallax and specular);
/// iOS/iPadOS uses token Lift for pointer hover and keyboard focus plus tactile `0.97` press scale.
public struct MultiplexTileButtonStyle: ButtonStyle {
    public init() {}

    public func makeBody(configuration: Configuration) -> some View {
        TileBody(configuration: configuration)
    }

    private struct TileBody: View {
        let configuration: Configuration
        @Environment(\.isFocused) private var isFocused
        @Environment(\.multiplexTheme) private var theme
        @Environment(\.accessibilityReduceMotion) private var reduceMotion

        var body: some View {
            configuration.label
                .multiplexLift(cornerRadius: theme.tileRadius, isActive: isFocused)
                .scaleEffect(configuration.isPressed && !reduceMotion ? MultiplexMotion.pressScale : 1)
                .opacity(configuration.isPressed ? theme.palette.textSecondary.alpha : 1)
                .animation(
                    reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexMotion.press,
                    value: configuration.isPressed
                )
        }
    }
}

extension View {
    public func multiplexTileStyle() -> some View {
        #if os(tvOS)
        buttonStyle(.card)
        #else
        buttonStyle(MultiplexTileButtonStyle())
        #endif
    }
}

#if os(iOS)
extension View {
    /// Bottom scroll-edge protection under the floating Liquid Glass tab bar: the system soft
    /// edge effect plus a non-interactive canvas fade, so bright artwork darkens as it slides
    /// under the bar instead of tinting the selected pill or colliding with captions.
    public func multiplexTabBarEdgeProtection() -> some View {
        modifier(TabBarEdgeProtection())
    }
}

private struct TabBarEdgeProtection: ViewModifier {
    @State private var bottomInset: CGFloat = 0
    @Environment(\.multiplexTheme) private var theme

    func body(content: Content) -> some View {
        // The fade starts `lead` above the bar's top edge and is opaque from the middle of the
        // bar inset down, so clipped captions never ghost beneath the bar.
        let lead = theme.gap * 2
        let height = lead + bottomInset
        let scrim = MultiplexTokens.Primitive.sheetScrimOpacity
        let canvas = theme.palette.canvas.color
        content
            .scrollEdgeEffectStyle(.soft, for: .bottom)
            .overlay(alignment: .bottom) {
                LinearGradient(
                    stops: [
                        .init(color: canvas.opacity(0), location: 0),
                        .init(color: canvas.opacity(scrim), location: lead / height),
                        .init(color: canvas, location: (lead + bottomInset / 2) / height),
                        .init(color: canvas, location: 1),
                    ],
                    startPoint: .top,
                    endPoint: .bottom
                )
                .frame(height: height)
                .offset(y: bottomInset)
                .allowsHitTesting(false)
                .accessibilityHidden(true)
            }
            .onGeometryChange(for: CGFloat.self) { proxy in
                proxy.safeAreaInsets.bottom
            } action: { inset in
                bottomInset = max(0, inset)
            }
    }
}
#endif
#endif
