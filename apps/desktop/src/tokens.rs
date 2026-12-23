//! Adapter mapping compiled `mpx-tokens` DTCG constants to Rune visual types.
//!
//! All colors, typography sizes, radii, focus lift metrics, and motion timings
//! originate from `mpx_tokens` (compiled from `spec/tokens/multiplex.tokens.json`).

use mpx_tokens::{
    Palette, Rgba8, Tier, TierCapabilities, TypeRole, focus, motion, primitive, typography,
};
use rune::{Color, Spring, TextStyle};
use std::cell::Cell;

/// Converts a compiled DTCG [`Rgba8`] token into a Rune sRGB [`Color`].
#[must_use]
pub fn rgba(c: Rgba8) -> Color {
    Color::srgba_u8(c.r, c.g, c.b, c.a)
}

/// Converts a compiled DTCG [`Rgba8`] token with an explicit opacity multiplier in `0.0..=1.0`.
#[must_use]
pub fn rgba_with_opacity(c: Rgba8, opacity: f32) -> Color {
    let clamped = opacity.clamp(0.0, 1.0);
    let alpha = ((f32::from(c.a) * clamped).round().clamp(0.0, 255.0)) as u8;
    Color::srgba_u8(c.r, c.g, c.b, alpha)
}

/// Returns the active Multiplex palette for the desktop tier.
#[must_use]
pub const fn desktop_palette(prefers_light: bool) -> Palette {
    mpx_tokens::palette(Tier::Tier1, prefers_light)
}

thread_local! {
    static ACTIVE: Cell<Palette> = const { Cell::new(desktop_palette(false)) };
}

/// Palette of the view being built, set by [`with_palette`]. Dark outside of one.
#[must_use]
pub fn palette() -> Palette {
    ACTIVE.get()
}

/// Builds a view, or one part of it, in `palette`. Element helpers read [`palette`] instead of
/// taking it as an argument, so nested parts such as the always-dark player can switch it.
pub fn with_palette<T>(palette: Palette, build: impl FnOnce() -> T) -> T {
    let outer = ACTIVE.replace(palette);
    let built = build();
    ACTIVE.set(outer);
    built
}

/// Returns Tier 1 desktop capabilities from `mpx-tokens`.
#[must_use]
pub const fn desktop_caps() -> TierCapabilities {
    mpx_tokens::capabilities(Tier::Tier1)
}

/// Builds a Rune [`TextStyle`] from a Multiplex [`TypeRole`], scaled to the desktop viewport height.
///
/// `mpx_tokens::typography::size_vh` defines each role as a percentage of viewport height,
/// floored at `typography::min_text_px(Tier::Tier1)`.
#[must_use]
pub fn text_style(role: TypeRole, viewport_h: f32, weight_boost: f32) -> TextStyle {
    let min_px = typography::min_text_px(Tier::Tier1) as f32;
    // Desktop sits closer than a TV, so the 10-foot vh scale is tightened uniformly. This keeps
    // the token ratios between roles (Display > Title > Body > Caption) intact.
    let size = (typography::size_vh(role) * viewport_h / 100.0 * DESKTOP_TYPE_DENSITY)
        .round()
        .max(min_px);
    let weight = (f32::from(typography::weight(Tier::Tier1)) + weight_boost).min(800.0);
    TextStyle::new(size, weight)
}

/// Uniform desktop tightening applied to the token type scale (see [`text_style`]).
const DESKTOP_TYPE_DENSITY: f32 = 0.93;

/// Blends two palette tokens in sRGB space (`t = 0` is `a`, `t = 1` is `b`).
#[must_use]
pub fn mix(a: Rgba8, b: Rgba8, t: f32) -> Color {
    let t = t.clamp(0.0, 1.0);
    let lerp = |x: u8, y: u8| (f32::from(x) + (f32::from(y) - f32::from(x)) * t).round() as u8;
    Color::srgba_u8(
        lerp(a.r, b.r),
        lerp(a.g, b.g),
        lerp(a.b, b.b),
        lerp(a.a, b.a),
    )
}

/// Spacing scale derived from compiled tile, sheet, scrubber, and poster-gap tokens.
pub mod space {
    use mpx_tokens::{TIER1, primitive};

    /// Hairline stroke.
    pub const LINE: f32 = TIER1.min_stroke_px as f32;
    pub const XS: f32 = primitive::TRANSPORT_SCRUBBER_HEIGHT_PX as f32;
    pub const SM: f32 = primitive::TILE_RADIUS_PX as f32;
    pub const MD: f32 = TIER1.poster_gap_px as f32 / 2.0;
    pub const LG: f32 = primitive::SHEET_RADIUS_PX as f32;
    pub const XL: f32 = TIER1.poster_gap_px as f32;
    /// Window safe margin.
    pub const GUTTER: f32 = XL + LG;
}

/// Translucency ladder derived from the compiled sheet and hero scrim opacities, so every veil,
/// hairline, and glass surface scales with the token source.
pub mod veil {
    use mpx_tokens::primitive;

    /// Hairline separators and resting glass edges.
    pub const FAINT: f32 = primitive::SHEET_SCRIM_OPACITY / 10.0;
    /// Resting fills for rows, bubbles, and ghost controls.
    pub const SOFT: f32 = primitive::SHEET_SCRIM_OPACITY / 6.0;
    /// Active frosted pills and hovered rows.
    pub const RAISED: f32 = primitive::SHEET_SCRIM_OPACITY / 4.0;
    /// Translucent progress tracks.
    pub const TRACK: f32 = primitive::SHEET_SCRIM_OPACITY / 2.5;
    /// Glass panels over artwork.
    pub const GLASS: f32 = primitive::SHEET_SCRIM_OPACITY;
    /// Dense scrims that carry text over artwork.
    pub const SCRIM: f32 = primitive::HERO_SCRIM_OPACITY;
}

/// Spring curve derived directly from `mpx_tokens::motion`.
#[must_use]
pub const fn lift_spring() -> Spring {
    let duration = motion::LIFT_MS as f32 / 1000.0;
    let bounce = (1.0 - motion::SPRING_DAMPING).max(0.0);
    Spring::new(duration, bounce)
}

/// Sheet / drawer spring derived directly from `mpx_tokens::motion::SHEET_MS`.
#[must_use]
pub const fn sheet_spring() -> Spring {
    let duration = motion::SHEET_MS as f32 / 1000.0;
    let bounce = (1.0 - motion::SPRING_DAMPING).max(0.0);
    Spring::new(duration, bounce)
}

/// Corner radius for media tiles from `mpx_tokens::primitive::TILE_RADIUS_PX`.
#[must_use]
pub const fn tile_radius() -> f32 {
    primitive::TILE_RADIUS_PX as f32
}

/// Corner radius for sheets and panels from `mpx_tokens::primitive::SHEET_RADIUS_PX`.
#[must_use]
pub const fn sheet_radius() -> f32 {
    primitive::SHEET_RADIUS_PX as f32
}

/// Focus outline width from `mpx_tokens::focus::OUTLINE_WIDTH_PX`.
#[must_use]
pub const fn focus_outline_width() -> f32 {
    focus::OUTLINE_WIDTH_PX as f32
}

/// Focus glow blur radius from `mpx_tokens::focus::GLOW_RADIUS_PX`.
#[must_use]
pub const fn focus_glow_radius() -> f32 {
    focus::GLOW_RADIUS_PX as f32
}
