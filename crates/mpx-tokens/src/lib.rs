#![cfg_attr(not(test), deny(clippy::unwrap_used, clippy::expect_used))]

//! Compiled Multiplex design tokens for Rune (desktop, Xbox One/X) and shared Rust crates.
//!
//! All token values come directly from `packages/tokens/generated/multiplex_tokens.rs`
//! (generated from `spec/tokens/multiplex.tokens.json`) via `include!` so there is a
//! single source of truth across CSS, Swift, Kotlin, Rust, and C11.

include!("../../../packages/tokens/generated/multiplex_tokens.rs");

impl Rgba8 {
    /// Returns normalized sRGB channels `(r, g, b, a)` in `0.0..=1.0`.
    #[must_use]
    pub fn as_f32_rgba(self) -> [f32; 4] {
        [
            f32::from(self.r) / 255.0,
            f32::from(self.g) / 255.0,
            f32::from(self.b) / 255.0,
            f32::from(self.a) / 255.0,
        ]
    }
}

/// Samples the compiled 256-entry `motion::EASE_LUT` curve (`cubic-bezier(0.22, 1, 0.36, 1)`)
/// for linear progress `t` in `0..=65535`, interpolating between adjacent LUT entries.
#[must_use]
pub const fn ease_sample(t: u16) -> u16 {
    let last = motion::EASE_LUT.len() - 1;
    let pos = (t as u32) * (last as u32);
    let idx = (pos / 65_535) as usize;
    let frac = pos % 65_535;
    if idx >= last {
        return motion::EASE_LUT[last];
    }
    let a = motion::EASE_LUT[idx] as u32;
    let b = motion::EASE_LUT[idx + 1] as u32;
    (a + ((b - a) * frac) / 65_535) as u16
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn palettes_match_tier_light_mode_rules() {
        assert_eq!(palette(Tier::Tier1, false), DARK);
        assert_eq!(palette(Tier::Tier1, true), LIGHT);
        assert_eq!(palette(Tier::Tier2, true), DARK);
        assert_eq!(palette(Tier::Tier3, true), DARK);
        assert_eq!(palette(Tier::Tier4, true), DARK);
        assert_eq!(DARK.canvas.packed(), 0x0A0A_0AFF);
        assert_eq!(DARK.accent, focus::OUTLINE_COLOR);
        assert_eq!(DARK.accent_glow, focus::GLOW_COLOR);
    }

    #[test]
    fn tier_capabilities_and_safe_rects_are_centered() {
        for tier in [Tier::Tier1, Tier::Tier2, Tier::Tier3, Tier::Tier4] {
            let caps = capabilities(tier);
            assert_eq!(caps.safe_rect.x * 2 + caps.safe_rect.w, caps.logical_width);
            assert_eq!(caps.safe_rect.y * 2 + caps.safe_rect.h, caps.logical_height);
            assert!(caps.min_stroke_px >= 1);
            assert!(caps.poster_width > 0 && caps.poster_height > 0);
        }
        assert_eq!(
            TIER4.safe_rect,
            Rect {
                x: 24,
                y: 18,
                w: 592,
                h: 444
            }
        );
        assert_eq!(TIER4.min_stroke_px, 2);
    }

    #[test]
    fn typography_and_motion_lut_invariants_hold() {
        for tier in [Tier::Tier1, Tier::Tier2, Tier::Tier3, Tier::Tier4] {
            let floor = typography::min_text_px(tier);
            for role in [
                TypeRole::Display,
                TypeRole::Title,
                TypeRole::Body,
                TypeRole::Caption,
                TypeRole::Overline,
            ] {
                assert!(typography::resolved_px(tier, role) >= floor);
            }
        }
        assert_eq!(motion::EASE_LUT.len(), 256);
        assert_eq!(ease_sample(0), 0);
        assert_eq!(ease_sample(u16::MAX), u16::MAX);
        let mut prev = 0u16;
        for step in 0..=64u32 {
            let t = ((step * u32::from(u16::MAX)) / 64) as u16;
            let sample = ease_sample(t);
            assert!(sample >= prev);
            prev = sample;
        }
    }
}
