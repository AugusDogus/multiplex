//! Adapter mapping compiled `mpx-tokens` DTCG constants to Rune visual types.
//!
//! All colors, typography sizes, radii, focus lift metrics, and motion timings
//! originate from `mpx_tokens` (compiled from `spec/tokens/multiplex.tokens.json`).

use mpx_tokens::{
    Palette, Rgba8, Tier, TierCapabilities, TypeRole, focus, motion, primitive, typography,
};
use rune::{Color, Spring, TextStyle};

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
    let raw_px = (typography::size_vh(role) * viewport_h / 100.0).round();
    // Keep desktop typography crisp while honoring the compiled token scale ratio.
    let size = (raw_px * 0.65).max(min_px);
    let weight = (f32::from(typography::weight(Tier::Tier1)) + weight_boost).min(700.0);
    TextStyle::new(size, weight)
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
