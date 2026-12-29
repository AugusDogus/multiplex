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

// Multiplex draws two layers, and the surface says which one a control belongs to:
//
// - Content layer: everything that scrolls or sits on the page, plus everything inside a floating
//   panel. Buttons use `multiplexButton`; surfaces are solid tokens. Never Liquid Glass.
// - Floating layer: navigation chrome and controls hovering over content or video. These use
//   `multiplexGlass` or `multiplexGlassButton`, and never sit inside another glass surface.
//   Neighbouring glass controls share a `multiplexGlassGroup`.

/// The one place Multiplex decides between Liquid Glass and an opaque surface. The tier gate
/// is the generated `Glass.isAvailable(on:)`; glass is for the floating layer only.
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
            // Glass takes its content out of hit testing: without a shape of its own, every button
            // on it or drawn with it is seen but never tapped.
            content.glassEffect(glass, in: shape).contentShape(shape)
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

/// Outline of a button: a capsule around its label, or a circle for a lone icon.
public enum MultiplexButtonShape: Sendable {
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

/// Places a label at its full width when it only just does not fit. Text can measure a fraction of a
/// point narrower than it draws, and in a row of buttons that cuts "Back" to "Ba…".
private struct WholeLabel: Layout {
    /// More than any rounding, and less than a letter.
    private static let slack: CGFloat = 2

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        guard let label = subviews.first else { return .zero }
        let size = label.sizeThatFits(proposal)
        return CGSize(width: size.width.rounded(.up), height: size.height)
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        guard let label = subviews.first else { return }
        let whole = label.sizeThatFits(.unspecified).width
        let isTight = whole > bounds.width - 1 && whole <= bounds.width + Self.slack
        label.place(at: CGPoint(x: bounds.midX, y: bounds.midY), anchor: .center, proposal: isTight ? .unspecified : ProposedViewSize(bounds.size))
    }
}

#if os(iOS)
/// Apple's minimum touch target; every Multiplex button is at least this tall.
private let minButtonHeight: CGFloat = 44
#else
/// tvOS buttons are focused, not touched, so their label sets the height.
private let minButtonHeight: CGFloat = 0
#endif

/// Content-layer button: solid accent when prominent, otherwise solid `surface2` with a hairline.
/// For anything that scrolls or sits on a page, and for controls inside a floating glass panel.
public struct MultiplexContentButtonStyle: ButtonStyle {
    let prominent: Bool
    let shape: MultiplexButtonShape

    public init(prominent: Bool = false, shape: MultiplexButtonShape = .capsule) {
        self.prominent = prominent
        self.shape = shape
    }

    public func makeBody(configuration: Configuration) -> some View {
        ButtonBody(
            configuration: configuration,
            prominent: prominent,
            shape: shape,
            surface: ContentButtonSurface(prominent: prominent)
        )
    }
}

/// Floating-layer button: Liquid Glass behind the same gate as `multiplexGlass`, or solid accent
/// when prominent. Only for controls hovering over content or video, never in content and never
/// inside another glass surface.
public struct MultiplexGlassButtonStyle: ButtonStyle {
    let prominent: Bool
    let shape: MultiplexButtonShape

    public init(prominent: Bool = false, shape: MultiplexButtonShape = .capsule) {
        self.prominent = prominent
        self.shape = shape
    }

    public func makeBody(configuration: Configuration) -> some View {
        ButtonBody(
            configuration: configuration,
            prominent: prominent,
            shape: shape,
            surface: GlassButtonSurface(prominent: prominent)
        )
    }
}

/// Layout, tint, press and focus feedback shared by both button layers; `surface` alone differs.
/// Honors destructive role tinting, tvOS focus lift, and `accessibilityReduceMotion`.
private struct ButtonBody<Surface: ViewModifier>: View {
    let configuration: ButtonStyleConfiguration
    let prominent: Bool
    let shape: MultiplexButtonShape
    let surface: Surface
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.isFocused) private var isFocused

    /// On Apple TV the accent marks focus, so it can only be on the focused button.
    private var isFilled: Bool {
        #if os(tvOS)
        isFocused
        #else
        prominent
        #endif
    }

    private var foregroundColor: Color {
        if isFilled {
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
        sizedLabel
            .foregroundStyle(foregroundColor)
            .modifier(surface)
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
            // A larger font can be off by more than that. A hair smaller reads better than a cut word.
            WholeLabel { configuration.label.minimumScaleFactor(0.9) }
                .padding(.horizontal, theme.gap * 0.9)
                .padding(.vertical, verticalPad)
                .frame(minHeight: minButtonHeight)
        case .circle:
            // The hidden line of text keeps the circle as tall as the capsules beside it.
            SquareLayout(minSide: minButtonHeight) {
                ZStack {
                    Text(verbatim: "M").hidden()
                    configuration.label
                }
                .padding(.vertical, verticalPad)
            }
        }
    }
}

private struct ContentButtonSurface: ViewModifier {
    let prominent: Bool
    #if os(tvOS)
    @Environment(\.isFocused) private var isFilled
    #else
    private var isFilled: Bool { prominent }
    #endif
    @Environment(\.multiplexTheme) private var theme

    func body(content: Content) -> some View {
        if isFilled {
            content.background(theme.palette.accent.color, in: Capsule())
        } else {
            content
                .background(theme.palette.surface2.color, in: Capsule())
                .overlay { ButtonHairline() }
        }
    }
}

private struct GlassButtonSurface: ViewModifier {
    let prominent: Bool
    #if os(tvOS)
    @Environment(\.isFocused) private var isFilled
    #else
    private var isFilled: Bool { prominent }
    #endif
    @Environment(\.multiplexTheme) private var theme

    func body(content: Content) -> some View {
        if isFilled {
            content.background(theme.palette.accent.color, in: Capsule())
        } else {
            content
                .multiplexGlass(in: Capsule(), interactive: true)
                .overlay { ButtonHairline() }
        }
    }
}

/// Keeps quiet buttons defined on white light-mode surfaces.
private struct ButtonHairline: View {
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Capsule()
            .strokeBorder(theme.hairlineColor, lineWidth: CGFloat(theme.capabilities.minStrokePx))
            .allowsHitTesting(false)
    }
}

/// Canvas fade behind floating top controls, so the status bar and the controls stay legible over
/// whatever scrolls beneath without a header slab. Ends clear one gap below the header.
public struct MultiplexTopEdgeScrim: View {
    let opacity: Double
    let coversHeader: Bool
    @Environment(\.multiplexTheme) private var theme

    /// - Parameters:
    ///   - opacity: Strength at the top edge.
    ///   - coversHeader: Keeps full strength down to the header's bottom edge before fading, for
    ///     headers with bare text. Otherwise the fade starts at the top.
    public init(opacity: Double, coversHeader: Bool = false) {
        self.opacity = opacity
        self.coversHeader = coversHeader
    }

    public var body: some View {
        let strong = theme.palette.canvas.color.opacity(opacity)
        let clear = theme.palette.canvas.color.opacity(0)
        VStack(spacing: 0) {
            if coversHeader { strong }
            LinearGradient(colors: [strong, clear], startPoint: .top, endPoint: .bottom)
                .frame(height: coversHeader ? theme.gap : nil)
        }
        .padding(.bottom, -theme.gap)
        .ignoresSafeArea(edges: .top)
        .allowsHitTesting(false)
        .accessibilityHidden(true)
    }
}

extension View {
    /// Liquid Glass behind this view when the tier allows it, otherwise `surface2`. Floating layer
    /// only: navigation chrome, and controls or panels hovering over content or video. Never on
    /// something that scrolls with content, and never inside another glass surface.
    public func multiplexGlass<S: Shape>(in shape: S, interactive: Bool = false) -> some View {
        modifier(MultiplexGlass(shape: shape, interactive: interactive))
    }

    /// Renders the glass controls inside this view as one group, so neighbours refract the content
    /// beneath them consistently instead of sampling each other. Zero spacing keeps each its own shape.
    public func multiplexGlassGroup() -> some View {
        GlassEffectContainer(spacing: 0) { self }
    }

    /// Button for a lone control floating over content or video. Buttons in content or inside a
    /// glass panel use `multiplexButton`. Icon-only buttons use `.circle`.
    public func multiplexGlassButton(prominent: Bool = false, shape: MultiplexButtonShape = .capsule) -> some View {
        buttonStyle(MultiplexGlassButtonStyle(prominent: prominent, shape: shape))
    }

    /// Solid content-layer button with `0.97` tactile press feedback: the default for every button
    /// on a page or inside a floating panel. Icon-only buttons use `.circle`.
    public func multiplexButton(prominent: Bool = false, shape: MultiplexButtonShape = .capsule) -> some View {
        buttonStyle(MultiplexContentButtonStyle(prominent: prominent, shape: shape))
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
