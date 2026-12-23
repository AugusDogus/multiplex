//! Hex colors as theme files write them.
use mpx_tokens::Rgba8;

/// Reads `#rgb`, `#rgba`, `#rrggbb` or `#rrggbbaa`, with or without the `#`.
pub fn parse(text: &str) -> Option<Rgba8> {
    let hex = text.trim().trim_start_matches('#');
    if !hex.bytes().all(|b| b.is_ascii_hexdigit()) {
        return None;
    }
    let full: String = match hex.len() {
        3 | 4 => hex.chars().flat_map(|c| [c, c]).collect(),
        6 | 8 => hex.into(),
        _ => return None,
    };
    let channel = |i: usize| u8::from_str_radix(full.get(i..i + 2)?, 16).ok();
    Some(Rgba8::new(
        channel(0)?,
        channel(2)?,
        channel(4)?,
        channel(6).unwrap_or(u8::MAX),
    ))
}

pub fn to_hex(c: Rgba8) -> String {
    format!("#{:02x}{:02x}{:02x}", c.r, c.g, c.b)
}

/// `amount` of `over` on top of `base`. The result is opaque.
pub fn blend(base: Rgba8, over: Rgba8, amount: f32) -> Rgba8 {
    let mix = |a: u8, b: u8| (f32::from(a) + (f32::from(b) - f32::from(a)) * amount).round() as u8;
    Rgba8::new(
        mix(base.r, over.r),
        mix(base.g, over.g),
        mix(base.b, over.b),
        u8::MAX,
    )
}

/// Draws a translucent color onto an opaque one.
pub fn flatten(c: Rgba8, base: Rgba8) -> Rgba8 {
    blend(base, c, f32::from(c.a) / 255.0)
}

/// WCAG relative luminance.
pub fn luminance(c: Rgba8) -> f32 {
    let linear = |v: u8| {
        let v = f32::from(v) / 255.0;
        if v <= 0.040_45 {
            v / 12.92
        } else {
            ((v + 0.055) / 1.055).powf(2.4)
        }
    };
    0.2126 * linear(c.r) + 0.7152 * linear(c.g) + 0.0722 * linear(c.b)
}

/// Luminance under which white text reads better than black.
pub const DARK_BELOW: f32 = 0.179;

pub fn contrast(a: Rgba8, b: Rgba8) -> f32 {
    let (a, b) = (luminance(a), luminance(b));
    (a.max(b) + 0.05) / (a.min(b) + 0.05)
}

/// `candidate` if it reads on `surface`, otherwise black or white, whichever does.
pub fn readable(surface: Rgba8, candidate: Rgba8) -> Rgba8 {
    if contrast(surface, candidate) >= 4.5 {
        candidate
    } else if luminance(surface) < DARK_BELOW {
        Rgba8::new(u8::MAX, u8::MAX, u8::MAX, u8::MAX)
    } else {
        Rgba8::new(0, 0, 0, u8::MAX)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn colors_read_every_css_hex_form() {
        let red = Rgba8::new(255, 0, 0, 255);
        for text in ["#f00", "f00", "#ff0000", "#FF0000FF", " #f00f "] {
            assert_eq!(parse(text), Some(red), "{text}");
        }
        assert_eq!(parse("#ff000080").map(|c| c.a), Some(128));
        for text in ["", "#ff", "#ggg", "red", "#ff00000"] {
            assert_eq!(parse(text), None, "{text}");
        }
        assert_eq!(to_hex(red), "#ff0000");
    }

    #[test]
    fn unreadable_text_becomes_black_or_white() {
        let black = Rgba8::new(0, 0, 0, 255);
        let white = Rgba8::new(255, 255, 255, 255);
        let grey = Rgba8::new(30, 30, 30, 255);
        assert_eq!(readable(black, grey), white);
        assert_eq!(readable(white, Rgba8::new(240, 240, 240, 255)), black);
        assert_eq!(readable(white, grey), grey);
        assert_eq!(flatten(Rgba8::new(255, 255, 255, 128), black).r, 128);
    }
}
