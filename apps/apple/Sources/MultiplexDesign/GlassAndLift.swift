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

private struct MultiplexGlassButton: ViewModifier {
    let prominent: Bool
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.chromeBackdrop) private var backdrop
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency

    func body(content: Content) -> some View {
        let glass = MultiplexGlass<Capsule>.usesGlass(tier: theme.tier, backdrop: backdrop, reduceTransparency: reduceTransparency)
        switch (glass, prominent) {
        case (true, true):
            content
                .foregroundStyle(theme.palette.onAccent.color)
                .buttonStyle(.glassProminent)
        case (true, false): content.buttonStyle(.glass)
        case (false, true):
            content
                .foregroundStyle(theme.palette.onAccent.color)
                .buttonStyle(.borderedProminent)
        case (false, false): content.buttonStyle(.bordered)
        }
    }
}

extension View {
    /// Liquid Glass chrome behind this view when the tier allows it, otherwise `surface2`.
    public func multiplexGlass<S: Shape>(in shape: S, interactive: Bool = false) -> some View {
        modifier(MultiplexGlass(shape: shape, interactive: interactive))
    }

    /// Native glass button style behind the same gate as `multiplexGlass`.
    public func multiplexGlassButton(prominent: Bool = false) -> some View {
        modifier(MultiplexGlassButton(prominent: prominent))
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
/// iOS/iPadOS uses token Lift for pointer hover and keyboard focus.
public struct MultiplexTileButtonStyle: ButtonStyle {
    public init() {}

    public func makeBody(configuration: Configuration) -> some View {
        TileBody(configuration: configuration)
    }

    private struct TileBody: View {
        let configuration: Configuration
        @Environment(\.isFocused) private var isFocused
        @Environment(\.multiplexTheme) private var theme

        var body: some View {
            configuration.label
                .multiplexLift(cornerRadius: theme.tileRadius, isActive: isFocused)
                .opacity(configuration.isPressed ? theme.palette.textSecondary.alpha : 1)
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
#endif
