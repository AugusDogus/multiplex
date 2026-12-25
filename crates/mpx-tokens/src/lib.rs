#![cfg_attr(not(test), deny(clippy::unwrap_used, clippy::expect_used))]

//! Compiled Multiplex design tokens for Rune (desktop, Xbox One/X) and shared Rust crates.
//!
//! All token values come directly from `packages/tokens/generated/multiplex_tokens.rs`
//! (generated from `spec/tokens/multiplex.tokens.json`) via `include!` so there is a
//! single source of truth across CSS, Swift, Kotlin, Rust, and C11.

include!("../../../packages/tokens/generated/multiplex_tokens.rs");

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
    fn resolved_text_never_drops_below_the_tier_floor() {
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
    }
}
