//! Plex artwork with procedural fallbacks for offline Multiplex surfaces.
//!
//! Fallback pixels use compiled `mpx-tokens` palette colors plus a per-title key color
//! pair ([`KeyColors`]), so snapshots, the hero backdrop, shelf tiles, and the mock video surface
//! all show distinct cinema art without network artwork or raw hex values.

use std::cell::{Cell, RefCell};
use std::collections::HashMap;
use std::io::Cursor;
use std::time::{Duration, Instant};

use crate::{
    catalog::Catalog,
    metadata::Metadata,
    net::{Client, Company, Session},
};
use mpx_protocol::{ArtworkRef, LibraryShelf, MediaItem, MediaKind};
use mpx_tokens::{Aspect, DARK, Rgba8, primitive};
use rune::Pixels;

/// Scene family painted for a title.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Motif {
    /// Silver-noir rain cityscape with cool atmospheric shafts and mist.
    NoirCity,
    /// Layered desert ridges under a pale sun.
    DuneSun,
    /// Radial speed-line burst over a neon skyline.
    NeoBurst,
    /// Sterile one-point-perspective office corridor.
    Corridor,
    /// News studio with bokeh, globe grid, and lower third.
    Broadcast,
    /// Concentric waveform rings for album covers.
    SonicRing,
    /// Dusk pagoda over hazy ridges and still water.
    DuskPagoda,
}

/// Per-title key colors, always derived from palette tokens.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct KeyColors {
    /// Dominant hue of the artwork, used for UI washes and focus glows.
    pub key: Rgba8,
    /// Secondary highlight hue.
    pub glow: Rgba8,
}

/// Deterministic artwork description for one title.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Artwork {
    pub motif: Motif,
    pub keys: KeyColors,
    seed: u32,
}

/// Texture role, which fixes the aspect ratio and resolution of a generated buffer.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum ArtSlot {
    /// Full-bleed 16:9 hero backdrop.
    Backdrop,
    /// Shelf tile at the media kind's native aspect ratio.
    Tile,
    /// 16:9 frame from an episode, or a category's artwork.
    Episode,
    /// Square portrait of a person.
    Avatar,
}

const AVATAR_PX: u32 = 160;

const HUES: [Rgba8; 5] = [
    DARK.accent,
    DARK.warning,
    DARK.live,
    DARK.host,
    DARK.sync_active,
];

impl Artwork {
    /// Resolves the motif and key colors for a rating key of the given media kind.
    #[must_use]
    pub fn new(key: &str, kind: MediaKind) -> Self {
        let seed = fnv1a(key);
        let pick = |offset: u32| HUES[((seed >> offset) % HUES.len() as u32) as usize];
        let keyed = |motif, key, glow| Self {
            motif,
            keys: KeyColors { key, glow },
            seed,
        };
        let lower = key.to_ascii_lowercase();
        match kind {
            MediaKind::Movie if lower.contains("blade-runner") => {
                keyed(Motif::NoirCity, DARK.accent, DARK.offline)
            }
            MediaKind::Movie if lower.contains("dune") => {
                keyed(Motif::DuneSun, DARK.warning, DARK.accent)
            }
            MediaKind::Movie if lower.contains("akira") => {
                keyed(Motif::NeoBurst, DARK.live, DARK.host)
            }
            MediaKind::Movie => {
                let motif = [Motif::NoirCity, Motif::DuneSun, Motif::NeoBurst][(seed % 3) as usize];
                keyed(motif, pick(3), pick(9))
            }
            MediaKind::Tv => keyed(Motif::Corridor, DARK.sync_active, DARK.host),
            MediaKind::LiveTv => keyed(Motif::Broadcast, DARK.live, DARK.host),
            MediaKind::Music if seed.is_multiple_of(2) => {
                keyed(Motif::SonicRing, DARK.sync_active, DARK.host)
            }
            MediaKind::Music => keyed(Motif::SonicRing, pick(5), pick(11)),
            MediaKind::Photo => keyed(Motif::DuskPagoda, DARK.warning, DARK.host),
        }
    }

    /// Native tile aspect ratio for a media kind, from `mpx_tokens::primitive`.
    #[must_use]
    pub const fn tile_aspect(kind: MediaKind) -> Aspect {
        match kind {
            MediaKind::Movie | MediaKind::Tv => primitive::TILE_POSTER,
            MediaKind::LiveTv => primitive::TILE_CHANNEL,
            MediaKind::Music => primitive::TILE_ALBUM,
            MediaKind::Photo => primitive::TILE_PHOTO,
        }
    }

    /// Paints the artwork into a tightly packed RGBA8 buffer of `width * height * 4` bytes.
    #[must_use]
    pub fn paint_rgba(&self, width: u32, height: u32) -> Vec<u8> {
        let (w, h) = (width.max(1) as usize, height.max(1) as usize);
        let ar = w as f32 / h as f32;
        let mut out = vec![0u8; w * h * 4];
        let canvas = rgb(DARK.canvas);
        for y in 0..h {
            let v = (y as f32 + 0.5) / h as f32;
            for x in 0..w {
                let u = (x as f32 + 0.5) / w as f32;
                let mut c = self.shade(u * ar, v, ar);
                // Film grain and a soft optical vignette.
                let grain = (hash2(x as u32, y as u32, self.seed ^ 0x9E37) - 0.5) * 0.035;
                let du = u - 0.5;
                let dv = v - 0.5;
                let vig = 1.0 - 0.55 * (du * du + dv * dv);
                c = mix(canvas, c, vig.clamp(0.0, 1.0));
                let px = (y * w + x) * 4;
                for (i, ch) in c.iter().enumerate() {
                    out[px + i] = to_u8(ch + grain);
                }
                out[px + 3] = 0xFF;
            }
        }
        out
    }

    /// Paints the artwork as a Rune [`Pixels`] image.
    #[must_use]
    pub fn pixels(&self, width: u32, height: u32) -> Pixels {
        Pixels::from_rgba(width, height, self.paint_rgba(width, height))
    }

    /// Pixel dimensions requested from the PMS photo transcoder. Hero backdrops span the full
    /// window, so they fetch 1920x1080 while procedural fallbacks keep the cheaper paint size.
    #[must_use]
    pub const fn fetch_size(slot: ArtSlot, kind: MediaKind) -> (u32, u32) {
        match slot {
            ArtSlot::Backdrop => (
                primitive::HERO_BACKDROP.w * 120,
                primitive::HERO_BACKDROP.h * 120,
            ),
            _ => Self::slot_size(slot, kind),
        }
    }

    /// Pixel dimensions generated for a slot and media kind.
    #[must_use]
    pub const fn slot_size(slot: ArtSlot, kind: MediaKind) -> (u32, u32) {
        match slot {
            ArtSlot::Episode => (
                primitive::HERO_BACKDROP.w * 40,
                primitive::HERO_BACKDROP.h * 40,
            ),
            ArtSlot::Backdrop => (
                primitive::HERO_BACKDROP.w * 64,
                primitive::HERO_BACKDROP.h * 64,
            ),
            ArtSlot::Avatar => (AVATAR_PX, AVATAR_PX),
            ArtSlot::Tile => {
                let a = Self::tile_aspect(kind);
                let unit = 384 / if a.w > a.h { a.w } else { a.h };
                (a.w * unit, a.h * unit)
            }
        }
    }

    fn shade(&self, x: f32, v: f32, ar: f32) -> V3 {
        match self.motif {
            Motif::NoirCity => self.noir_city(x, v, ar),
            Motif::DuneSun => self.dune_sun(x, v, ar),
            Motif::NeoBurst => self.neo_burst(x, v, ar),
            Motif::Corridor => self.corridor(x, v, ar),
            Motif::Broadcast => self.broadcast(x, v, ar),
            Motif::SonicRing => self.sonic_ring(x, v, ar),
            Motif::DuskPagoda => self.dusk_pagoda(x, v, ar),
        }
    }

    fn noir_city(&self, x: f32, v: f32, ar: f32) -> V3 {
        let s = self.seed;
        let canvas = rgb(DARK.canvas);
        let key = rgb(self.keys.key);
        let glow = rgb(self.keys.glow);
        // Cool graphite body tone and a restrained silver highlight.
        let steel = mix(canvas, glow, 0.55);
        let silver = mix(glow, key, 0.45);
        let horizon = 0.66;
        // Charcoal zenith to a pale silver horizon haze.
        let t = smoothstep(0.0, horizon, v);
        let mut sky = mix(mix(canvas, steel, 0.3), mix(steel, silver, 0.35), t * t);
        // Diffuse moonlit glow behind the towers.
        let gx = ar * 0.68;
        let d = ((x - gx).powi(2) + (v - 0.52).powi(2) * 1.6).sqrt();
        sky = add(sky, scale(silver, 0.32 * (-d * 3.2).exp()));
        // Atmospheric shafts fanning out of the glow.
        let ray = fbm((v - 0.52).atan2(x - gx) * 9.0, 0.5, s ^ 3, 2);
        sky = add(
            sky,
            scale(silver, 0.1 * smoothstep(0.45, 0.8, ray) * (-d * 1.4).exp()),
        );
        // Drifting fog bands.
        let fog = fbm(x * 2.2, v * 7.0, s, 4);
        sky = mix(sky, silver, 0.14 * fog * t);

        let mut c = sky;
        // Three skyline layers, hazier toward the back.
        for layer in 0..3u32 {
            let depth = layer as f32 / 2.0;
            let density = 7.0 + layer as f32 * 5.0;
            let col = (x * density + layer as f32 * 3.7).floor();
            let ci = col as i32 as u32;
            let hgt = 0.12 + 0.34 * hash2(ci, layer, s) * (1.0 - depth * 0.45);
            let spire = hash2(ci, layer + 17, s) > 0.82;
            let fx = (x * density + layer as f32 * 3.7).fract();
            let base = horizon + 0.05 + depth * 0.1;
            let mut top = base - hgt;
            if spire && (fx - 0.5).abs() < 0.08 {
                top -= 0.08;
            }
            if v > top {
                let haze = 0.62 - depth * 0.42;
                let silhouette = mix(canvas, steel, 0.1 + 0.1 * (1.0 - depth));
                c = mix(silhouette, sky, haze.clamp(0.0, 1.0));
                // Cool lit windows on the nearer layers.
                if layer > 0 {
                    let wy = ((v - top) * 120.0).floor() as i32 as u32;
                    let wx = (fx * 6.0).floor() as u32;
                    let odds = if layer == 1 { 0.95 } else { 0.92 };
                    let lit = hash2(ci * 7 + wx, wy, s ^ layer) > odds;
                    let in_cell = ((v - top) * 120.0).fract() < 0.45 && (fx * 6.0).fract() < 0.45;
                    if lit && in_cell && fx > 0.08 && fx < 0.92 {
                        c = mix(c, mix(silver, key, 0.35), 0.6 - depth * 0.25);
                    }
                }
            }
        }
        // Wet street mirroring the silver glow.
        if v > 0.9 {
            let r = (v - 0.9) / 0.1;
            c = mix(
                c,
                mix(canvas, silver, 0.1 + 0.1 * fbm(x * 30.0, v * 4.0, s, 2)),
                r,
            );
        }
        // Lone figure in a long coat, lit from behind.
        let fx = ar * 0.33;
        let head = ((x - fx).powi(2) + (v - 0.815).powi(2)).sqrt() < 0.011;
        let coat_w = 0.012 + (v - 0.83).max(0.0) * 0.25;
        let coat = v > 0.826 && v < 0.905 && (x - fx).abs() < coat_w;
        if head || coat {
            c = mix(canvas, c, 0.08);
        }
        // Slanted rain streaks over the whole frame.
        let slant = x + v * 0.12;
        let lane = (slant * 150.0).floor() as i32 as u32;
        let drop = hash2(lane, 5, s ^ 0x5A17);
        let seg = (v * 5.0 + drop * 13.0).fract();
        if drop > 0.62 && seg < 0.22 && (slant * 150.0).fract() < 0.14 {
            c = add(c, scale(silver, 0.1 + 0.08 * drop));
        }
        // Low rain mist over everything.
        let mist = smoothstep(0.6, 0.98, v) * fbm(x * 3.0 + 9.0, v * 10.0, s ^ 7, 3);
        mix(c, silver, 0.2 * mist)
    }

    fn dune_sun(&self, x: f32, v: f32, ar: f32) -> V3 {
        let s = self.seed;
        let canvas = rgb(DARK.canvas);
        let key = rgb(self.keys.key);
        let glow = rgb(self.keys.glow);
        let pale = mix(glow, rgb(DARK.text_primary), 0.45);
        let t = smoothstep(0.0, 0.6, v);
        let mut c = mix(mix(canvas, key, 0.35), mix(key, pale, 0.55), t);
        // Pale sun with a wide halo.
        let (sx, sy) = (ar * 0.62, 0.34);
        let d = ((x - sx).powi(2) + (v - sy).powi(2)).sqrt();
        c = add(c, scale(pale, 0.35 * (-d * 5.0).exp()));
        if d < 0.11 {
            c = mix(
                c,
                mix(pale, rgb(DARK.text_primary), 0.4),
                smoothstep(0.11, 0.1, d),
            );
        }
        // Dust haze.
        c = mix(c, pale, 0.1 * fbm(x * 1.5, v * 5.0, s, 3));
        for layer in 0..4u32 {
            let depth = 1.0 - layer as f32 / 3.0;
            let f = 2.2 + layer as f32 * 1.4;
            let ph = hash2(layer, 3, s) * std::f32::consts::TAU;
            let ridge = 0.56
                + layer as f32 * 0.1
                + 0.05 * (x * f + ph).sin()
                + 0.04 * fbm(x * f * 0.8, layer as f32, s, 3);
            if v > ridge {
                let slope = (x * f + ph).cos();
                let lit = 0.5 + 0.5 * slope;
                let near = mix(mix(canvas, key, 0.55), mix(key, pale, 0.25), lit);
                let far = mix(c, near, 0.35);
                let tone = mix(near, far, depth * 0.7);
                let ripples =
                    0.04 * ((v * 220.0 + x * 40.0 + fbm(x * 6.0, v * 6.0, s, 2) * 8.0).sin());
                c = add(tone, [ripples; 3]);
                // Shadowed crest line.
                if v - ridge < 0.006 {
                    c = mix(c, canvas, 0.25 * (1.0 - depth));
                }
            }
        }
        c
    }

    fn neo_burst(&self, x: f32, v: f32, ar: f32) -> V3 {
        let s = self.seed;
        let canvas = rgb(DARK.canvas);
        let key = rgb(self.keys.key);
        let glow = rgb(self.keys.glow);
        let white = rgb(DARK.text_primary);
        let (cx, cy) = (ar * 0.5, 0.42);
        let (dx, dy) = (x - cx, v - cy);
        let r = (dx * dx + dy * dy).sqrt();
        let ang = dy.atan2(dx);
        let mut c = mix(mix(canvas, key, 0.55), canvas, smoothstep(0.0, 0.9, r));
        // Radial speed lines.
        let bin = ((ang + std::f32::consts::PI) * 36.0).floor() as u32;
        let streak = hash2(bin, 1, s);
        if streak > 0.55 {
            let fade = (-r * 2.2).exp() * (streak - 0.55) * 2.2;
            c = add(c, scale(mix(key, white, 0.3), fade));
        }
        // White-hot core.
        c = add(c, scale(mix(key, white, 0.7), (-r * 9.0).exp()));
        if r < 0.07 {
            c = mix(c, white, smoothstep(0.07, 0.05, r));
        }
        // Shockwave ring.
        c = add(c, scale(glow, 0.5 * (-(r - 0.22).abs() * 60.0).exp()));
        // Neon skyline.
        let col = (x * 16.0).floor() as u32;
        let top = 0.74 - 0.16 * hash2(col, 9, s);
        if v > top {
            c = mix(canvas, key, 0.06);
            let wy = ((v - top) * 120.0).floor() as u32;
            let wx = ((x * 16.0).fract() * 6.0).floor() as u32;
            if hash2(col * 13 + wx, wy, s) > 0.95 {
                c = mix(c, if wx.is_multiple_of(2) { key } else { glow }, 0.8);
            }
        }
        // Tail-light trail across the street.
        let trail = (-(v - 0.86).abs() * 160.0).exp() * smoothstep(0.1 * ar, 0.75 * ar, x);
        add(c, scale(mix(key, white, 0.2), trail))
    }

    fn corridor(&self, x: f32, v: f32, ar: f32) -> V3 {
        let s = self.seed;
        let canvas = rgb(DARK.canvas);
        let white = rgb(DARK.text_primary);
        let key = rgb(self.keys.key);
        let glow = rgb(self.keys.glow);
        let wall_tone = mix(white, glow, 0.08);
        let (dx, dy) = (x - ar * 0.5, v - 0.46);
        let (hw, hh) = (0.55, 0.42);
        let side = dx.abs() / hw > dy.abs() / hh;
        let z = if side {
            hw / dx.abs().max(1e-4)
        } else {
            hh / dy.abs().max(1e-4)
        };
        let far = 9.0;
        let mut c = if z > far {
            // Lit doorway at the vanishing point.
            mix(white, glow, 0.12)
        } else if side {
            let panel = (z * 1.3).fract() < 0.04;
            let base = mix(wall_tone, canvas, 0.15);
            if panel { mix(base, canvas, 0.25) } else { base }
        } else if dy > 0.0 {
            // Green carpet with subtle pile noise.
            let carpet = mix(mix(canvas, key, 0.55), key, 0.15);
            add(carpet, [0.05 * (fbm(dx * z * 6.0, z * 3.0, s, 2) - 0.5); 3])
        } else {
            let strip = (z * 1.3 + 0.5).fract() < 0.12 && (dx * z).abs() < 0.3;
            if strip {
                white
            } else {
                mix(wall_tone, canvas, 0.08)
            }
        };
        // Depth fog toward the bright far end, darkening near the lens.
        let fog = smoothstep(1.0, far, z);
        c = mix(c, mix(white, glow, 0.1), fog * 0.65);
        c = mix(mix(canvas, key, 0.2), c, smoothstep(0.6, 2.2, z).max(0.35));
        // Small figure in the distance.
        let fz = 4.6;
        let (fx, fy) = (0.0, hh / fz);
        let fh = 0.32 / fz;
        let in_fig = (dx - fx).abs() < 0.018 && dy < fy && dy > fy - fh;
        let fig_head = ((dx - fx).powi(2) + (dy - (fy - fh - 0.012)).powi(2)).sqrt() < 0.012;
        if in_fig || fig_head {
            c = mix(canvas, c, 0.25);
        }
        c
    }

    fn broadcast(&self, x: f32, v: f32, ar: f32) -> V3 {
        let s = self.seed;
        let canvas = rgb(DARK.canvas);
        let white = rgb(DARK.text_primary);
        let key = rgb(self.keys.key);
        let glow = rgb(self.keys.glow);
        let diag = (x / ar * 0.6 + v * 0.4).clamp(0.0, 1.0);
        let mut c = mix(mix(canvas, glow, 0.45), mix(canvas, key, 0.35), diag);
        // Bokeh city lights.
        for i in 0..14u32 {
            let bx = hash2(i, 1, s) * ar;
            let by = hash2(i, 2, s) * 0.6;
            let br = 0.03 + 0.05 * hash2(i, 3, s);
            let d = ((x - bx).powi(2) + (v - by).powi(2)).sqrt();
            let tint = if i % 3 == 0 {
                key
            } else if i % 3 == 1 {
                glow
            } else {
                white
            };
            c = add(c, scale(tint, 0.18 * smoothstep(br, br * 0.7, d)));
        }
        // Glowing globe grid.
        let (gx, gy, gr) = (ar * 0.72, 0.42, 0.3);
        let (dx, dy) = (x - gx, v - gy);
        let d = (dx * dx + dy * dy).sqrt();
        if d < gr {
            let lat = (dy / gr).asin();
            let lon = (dx / (gr * lat.cos().max(0.05))).clamp(-1.0, 1.0).asin();
            let grid = ((lat * 6.0).sin().abs() < 0.06) || ((lon * 6.0).sin().abs() < 0.06);
            c = add(c, scale(glow, 0.12));
            if grid {
                c = add(c, scale(mix(glow, white, 0.4), 0.35));
            }
        }
        c = add(c, scale(glow, 0.3 * (-(d - gr).abs() * 50.0).exp()));
        // Lower third.
        if v > 0.7 && v < 0.79 && x < ar * 0.62 {
            c = mix(key, mix(key, canvas, 0.2), (v - 0.7) / 0.09);
            if x < ar * 0.04 {
                c = white;
            }
        } else if (0.79..0.83).contains(&v) && x < ar * 0.62 {
            c = mix(white, canvas, 0.12);
        }
        // Anchor desk.
        if v > 0.86 {
            let edge = (-(v - 0.86) * 90.0).exp();
            c = add(
                mix(canvas, glow, 0.12),
                scale(mix(glow, white, 0.5), 0.5 * edge),
            );
        }
        c
    }

    fn sonic_ring(&self, x: f32, v: f32, ar: f32) -> V3 {
        let s = self.seed;
        let canvas = rgb(DARK.canvas);
        let white = rgb(DARK.text_primary);
        let key = rgb(self.keys.key);
        let glow = rgb(self.keys.glow);
        let (dx, dy) = (x - ar * 0.5, v - 0.5);
        let r = (dx * dx + dy * dy).sqrt();
        let ang = dy.atan2(dx);
        let mut c = mix(mix(canvas, glow, 0.35), canvas, smoothstep(0.0, 0.75, r));
        // Vinyl grooves.
        c = add(c, [0.025 * (r * 420.0).sin(); 3]);
        for ring in 0..3u32 {
            let base = 0.2 + ring as f32 * 0.085;
            let wave = 0.018
                * (ang * (6.0 + ring as f32 * 5.0) + hash2(ring, 0, s) * std::f32::consts::TAU)
                    .sin()
                * fbm(ang * 2.0, ring as f32, s, 2);
            let e = (-(r - base - wave).abs() * 140.0).exp();
            let tint = match ring {
                0 => mix(key, white, 0.4),
                1 => key,
                _ => glow,
            };
            c = add(c, scale(tint, 0.9 * e));
        }
        // Center label.
        if r < 0.1 {
            c = mix(c, mix(key, canvas, 0.25), smoothstep(0.1, 0.095, r));
            if r < 0.012 {
                c = canvas;
            }
        }
        c
    }

    fn dusk_pagoda(&self, x: f32, v: f32, ar: f32) -> V3 {
        let s = self.seed;
        let canvas = rgb(DARK.canvas);
        let white = rgb(DARK.text_primary);
        let key = rgb(self.keys.key);
        let glow = rgb(self.keys.glow);
        let horizon = 0.68;
        let t = smoothstep(0.0, horizon, v);
        let top = mix(canvas, glow, 0.4);
        let mid = mix(glow, key, 0.6);
        let low = mix(key, white, 0.35);
        let mut c = if t < 0.6 {
            mix(top, mid, t / 0.6)
        } else {
            mix(mid, low, (t - 0.6) / 0.4)
        };
        // Setting sun.
        let d = ((x - ar * 0.3).powi(2) + (v - 0.6).powi(2)).sqrt();
        c = add(c, scale(low, 0.4 * (-d * 6.0).exp()));
        // Hazy ridges.
        for layer in 0..2u32 {
            let ridge =
                0.5 + layer as f32 * 0.08 + 0.08 * fbm(x * 2.5 + layer as f32 * 5.0, 1.0, s, 4);
            if v > ridge && v < horizon {
                c = mix(c, mix(canvas, glow, 0.35), 0.35 + layer as f32 * 0.2);
            }
        }
        // Five-tier pagoda silhouette.
        let px = ar * 0.68;
        let dxp = (x - px).abs();
        let mut pagoda = dxp < 0.004 && v > 0.16 && v < 0.24;
        for tier in 0..5u32 {
            let ty = 0.24 + tier as f32 * 0.088;
            let roof_w = 0.06 + tier as f32 * 0.016;
            let body_w = roof_w * 0.55;
            let in_roof = v > ty && v < ty + 0.022 && dxp < roof_w + (v - ty) * 0.5;
            let lift = v > ty - 0.012 && v < ty && dxp > roof_w - 0.012 && dxp < roof_w + 0.004;
            let in_body = v >= ty + 0.022 && v < ty + 0.088 && dxp < body_w;
            pagoda |= in_roof || lift || in_body;
        }
        if pagoda && v < horizon {
            c = mix(canvas, glow, 0.08);
        }
        // Tree line.
        let trees = horizon - 0.04 - 0.05 * fbm(x * 14.0, 2.0, s, 3);
        if v > trees && v < horizon {
            c = mix(canvas, glow, 0.06);
        }
        // Mirrored water with ripples.
        if v >= horizon {
            let mv = horizon - (v - horizon) * 1.2;
            let ripple = 0.006 * (v * 260.0 + fbm(x * 8.0, v * 30.0, s, 2) * 6.0).sin();
            let refl = self.dusk_sky_only(x + ripple, mv.max(0.0), ar);
            c = mix(refl, canvas, 0.35 + 0.4 * (v - horizon) / (1.0 - horizon));
        }
        c
    }

    fn dusk_sky_only(&self, x: f32, v: f32, ar: f32) -> V3 {
        let canvas = rgb(DARK.canvas);
        let white = rgb(DARK.text_primary);
        let key = rgb(self.keys.key);
        let glow = rgb(self.keys.glow);
        let t = smoothstep(0.0, 0.68, v);
        let top = mix(canvas, glow, 0.4);
        let mid = mix(glow, key, 0.6);
        let low = mix(key, white, 0.35);
        let c = if t < 0.6 {
            mix(top, mid, t / 0.6)
        } else {
            mix(mid, low, (t - 0.6) / 0.4)
        };
        let d = ((x - ar * 0.3).powi(2) + (v - 0.6).powi(2)).sqrt();
        add(c, scale(low, 0.4 * (-d * 6.0).exp()))
    }
}

/// Bytes of images kept before the least recently drawn ones are dropped: over 600 posters, or 30
/// backdrops. Scrolling a library of thousands must not hold every poster it passed.
const MAX_BYTES: usize = 256 << 20;

/// How long a tile whose image failed to load waits before asking for it again.
pub(crate) const RETRY_AFTER: Duration = Duration::from_secs(30);

struct Image {
    pixels: Pixels,
    ink: Option<Ink>,
    drawn: Cell<u64>,
}

/// How bright a picture is whose ground can be seen through, such as a channel's logo.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Ink {
    Dark,
    Light,
}

impl Ink {
    /// `None` for a picture that brings its own ground.
    fn of(rgba: &[u8]) -> Option<Self> {
        let (mut drawn, mut light) = (0_u64, 0_u64);
        let mut count = 0_u64;
        for px in rgba.as_chunks::<4>().0 {
            count += 1;
            if px[3] >= 128 {
                drawn += 1;
                // Rec. 709 weights, in 1/256.
                light +=
                    (u64::from(px[0]) * 54 + u64::from(px[1]) * 183 + u64::from(px[2]) * 19) / 256;
            }
        }
        // Rounded corners alone do not count as see-through.
        if drawn == 0 || drawn * 10 > count * 9 {
            return None;
        }
        Some(if light / drawn < 96 {
            Self::Dark
        } else {
            Self::Light
        })
    }
}

impl Image {
    fn bytes(&self) -> usize {
        self.pixels.rgba().len()
    }
}

/// Per-session artwork cache keyed by rating key and slot.
#[derive(Default)]
pub struct ArtworkCache {
    images: RefCell<HashMap<(String, ArtSlot), Image>>,
    /// Procedural fallbacks, kept apart so they never pass for artwork the server sent.
    painted: RefCell<HashMap<(String, ArtSlot), Pixels>>,
    /// Images a view drew without, and every key ever asked for, so each is fetched once.
    wanted: RefCell<Vec<ArtRequest>>,
    /// When each fetch failed, or `None` for one under way or done.
    asked: RefCell<HashMap<(String, ArtSlot), Option<Instant>>>,
    clock: Cell<u64>,
    wake: Option<rune::Waker>,
}

impl ArtworkCache {
    fn insert_encoded(&self, item_key: &str, slot: ArtSlot, bytes: &[u8]) -> bool {
        let Ok(mut reader) = image::ImageReader::new(Cursor::new(bytes)).with_guessed_format()
        else {
            return false;
        };
        let mut limits = image::Limits::default();
        limits.max_image_width = Some(4096);
        limits.max_image_height = Some(4096);
        limits.max_alloc = Some(64 * 1024 * 1024);
        reader.limits(limits);
        let Ok(decoded) = reader.decode() else {
            return false;
        };
        let rgba = decoded.into_rgba8();
        let ink = Ink::of(&rgba);
        let pixels = Pixels::from_rgba(rgba.width(), rgba.height(), rgba.into_raw());
        let drawn = Cell::new(self.clock.get());
        self.images
            .borrow_mut()
            .insert((item_key.to_owned(), slot), Image { pixels, ink, drawn });
        true
    }

    /// The image for `request`, or `None` while it is fetched. A view asks by drawing, so only
    /// what is on screen is ever loaded.
    pub(crate) fn want(&self, request: ArtRequest) -> Option<Pixels> {
        self.want_at(request, Instant::now())
    }

    pub(crate) fn want_at(&self, request: ArtRequest, now: Instant) -> Option<Pixels> {
        let found = self.loaded(&request.key, request.slot);
        let key = (request.key.clone(), request.slot);
        let mut asked = self.asked.borrow_mut();
        let due = asked.get(&key).is_none_or(|failed| {
            failed.is_some_and(|at| now.saturating_duration_since(at) >= RETRY_AFTER)
        });
        if found.is_none() && due {
            asked.insert(key, None);
            let mut wanted = self.wanted.borrow_mut();
            wanted.push(request);
            // One wake is enough for everything a frame asks for.
            if wanted.len() == 1
                && let Some(wake) = &self.wake
            {
                wake();
            }
        }
        found
    }

    /// Has every image that could not be loaded asked for again when it is drawn next.
    pub(crate) fn ask_again(&self) {
        self.asked.borrow_mut().retain(|_, failed| failed.is_none());
    }

    /// Whether the poster of `item` is here, or will not come. One that was never asked for is asked for.
    pub(crate) fn is_settled(&self, item: &Metadata) -> bool {
        let (key, path) = item.poster();
        let Some(path) = path else {
            return true;
        };
        let request = ArtRequest {
            key: key.into(),
            kind: item.kind().media(),
            slot: ArtSlot::Tile,
            path: path.into(),
            source: ArtSource::Server,
        };
        self.want(request).is_some() || self.has_failed(key, ArtSlot::Tile)
    }

    /// Whether an image could not be loaded, and waits to be asked for again.
    pub(crate) fn has_failed(&self, key: &str, slot: ArtSlot) -> bool {
        let asked = self.asked.borrow();
        asked
            .get(&(key.to_owned(), slot))
            .is_some_and(Option::is_some)
    }

    pub(crate) fn take_wanted(&self) -> Vec<ArtRequest> {
        self.wanted.take()
    }

    /// Runs `wake` when a view draws without an image, so the app comes back to fetch it.
    pub(crate) fn wake_with(&mut self, wake: Option<rune::Waker>) {
        self.wake = wake;
    }

    /// Drops the images drawn longest ago. One that is needed again is asked for again.
    fn trim(&self, limit: usize) {
        let mut images = self.images.borrow_mut();
        let mut held: usize = images.values().map(Image::bytes).sum();
        if held <= limit {
            return;
        }
        let mut ages: Vec<_> = images
            .iter()
            .map(|(key, image)| (image.drawn.get(), key.clone()))
            .collect();
        ages.sort_unstable_by_key(|(drawn, _)| *drawn);
        let mut asked = self.asked.borrow_mut();
        for (_, key) in ages {
            if held <= limit {
                break;
            }
            held -= images.remove(&key).map_or(0, |image| image.bytes());
            asked.remove(&key);
        }
    }

    /// Returns (painting on first use) the artwork image for `item` in `slot`.
    pub fn pixels(&self, item: &MediaItem, slot: ArtSlot) -> Pixels {
        self.by_key(item.key(), item.media_kind(), slot)
    }
    /// Artwork the server sent, never a painted fallback.
    pub(crate) fn loaded(&self, key: &str, slot: ArtSlot) -> Option<Pixels> {
        let images = self.images.borrow();
        let image = images.get(&(key.to_owned(), slot))?;
        self.clock.set(self.clock.get() + 1);
        image.drawn.set(self.clock.get());
        Some(image.pixels.clone())
    }
    pub(crate) fn ink(&self, key: &str, slot: ArtSlot) -> Option<Ink> {
        self.images.borrow().get(&(key.to_owned(), slot))?.ink
    }
    pub(crate) fn extend(&self, other: Self) {
        let arrived = other.images.into_inner();
        for image in arrived.values() {
            image.drawn.set(self.clock.get());
        }
        self.images.borrow_mut().extend(arrived);
        // `other` was never drawn from, so all it asked for are its failures.
        self.asked.borrow_mut().extend(other.asked.into_inner());
        self.trim(MAX_BYTES);
    }
    pub(crate) fn by_key(&self, key: &str, kind: MediaKind, slot: ArtSlot) -> Pixels {
        let cache_key = (key.to_owned(), slot);
        if let Some(found) = self.loaded(key, slot) {
            return found;
        }
        self.painted
            .borrow_mut()
            .entry(cache_key)
            .or_insert_with(|| {
                let (w, h) = Artwork::slot_size(slot, kind);
                Artwork::new(key, kind).pixels(w, h)
            })
            .clone()
    }
}

// Each loader stages its own images, then hands the entire cache to the Rune state.
thread_local! {
    static STAGED: ArtworkCache = ArtworkCache::default();
}

pub fn insert_encoded(item_key: &str, slot: ArtSlot, bytes: &[u8]) -> bool {
    STAGED.with(|cache| cache.insert_encoded(item_key, slot, bytes))
}

pub fn pixels_for(item: &MediaItem, slot: ArtSlot) -> Pixels {
    STAGED.with(|cache| cache.pixels(item, slot))
}

pub(crate) fn take_staged() -> ArtworkCache {
    STAGED.with(|cache| ArtworkCache {
        images: RefCell::new(cache.images.take()),
        ..Default::default()
    })
}

pub(crate) fn references(item: &MediaItem) -> &ArtworkRef {
    match item {
        MediaItem::Movie(m) => &m.artwork,
        MediaItem::Tv(t) => &t.artwork,
        MediaItem::LiveTv(c) => &c.artwork,
        MediaItem::Music(m) => &m.artwork,
        MediaItem::Photo(p) => &p.artwork,
    }
}

/// Posters fetched per shelf up front: two full 7-across Library rows at the default window.
const PREFETCH_TILES: usize = 16;

pub fn prefetch_artwork(session: &Session, catalog: &Catalog) {
    let mut requests = Vec::new();
    for shows in catalog
        .shows
        .chunk_by(|a, b| a.section_key == b.section_key)
    {
        for (i, show) in shows.iter().take(PREFETCH_TILES).enumerate() {
            if let Some(path) = &show.thumb {
                requests.push((show.key.as_str(), MediaKind::Tv, ArtSlot::Tile, path));
            }
            if i == 0
                && let Some(path) = show.art.as_ref().or(show.thumb.as_ref())
            {
                requests.push((show.key.as_str(), MediaKind::Tv, ArtSlot::Backdrop, path));
            }
        }
    }
    for shelf in &catalog.shelves {
        requests.extend(shelf_requests(shelf));
    }
    fetch_batch(session, &requests);
}

fn shelf_requests(shelf: &LibraryShelf) -> Vec<(&str, MediaKind, ArtSlot, &String)> {
    let display = crate::catalog::shelf_display_items(shelf);
    let mut requests = Vec::new();
    if let Some((_, hero)) = display.first() {
        let art = references(hero);
        if let Some(path) = art.art.as_ref().or(art.thumb.as_ref()) {
            requests.push((hero.key(), hero.media_kind(), ArtSlot::Backdrop, path));
        }
    }
    for (_, item) in display.into_iter().take(PREFETCH_TILES) {
        if let Some(path) = &references(item).thumb {
            requests.push((item.key(), item.media_kind(), ArtSlot::Tile, path));
        }
    }
    requests
}

pub(crate) fn refresh_recent(
    session: &Session,
    shelf: &LibraryShelf,
    previous: Option<&LibraryShelf>,
) {
    let old = previous.map(shelf_requests).unwrap_or_default();
    let mut requests = shelf_requests(shelf);
    requests.retain(|request| !old.contains(request));
    fetch_batch(session, &requests);
}

/// Loads one poster per Watch Together room, stored under the room's own id.
pub(crate) fn fetch_room_posters(session: &Session, rooms: &[(String, String)]) -> ArtworkCache {
    let items: Vec<_> = rooms
        .iter()
        .filter_map(|(room, key)| Some((room, session.library_item(key).ok()?)))
        .collect();
    let requests: Vec<_> = items
        .iter()
        .filter_map(|(room, item)| {
            let path = references(item).thumb.as_ref()?;
            Some((room.as_str(), MediaKind::Movie, ArtSlot::Tile, path))
        })
        .collect();
    fetch_batch(session, &requests);
    take_staged()
}

/// What Home shows of itself at once in a large window.
const FIRST_ROWS: usize = 4;
const FIRST_TILES: usize = 12;
/// Images decoded side by side for it.
const FIRST_LANES: usize = 8;

/// The pictures of the Home that was kept, as it is drawn first.
pub(crate) fn first_page(session: &Session, catalog: &Catalog, company: &Company) -> ArtworkCache {
    let recent = catalog.shelves.iter().find(|s| s.shelf_id == "recent");
    let recent = recent.map(|shelf| shelf.items.iter().map(Metadata::from).collect::<Vec<_>>());
    let rows = recent
        .iter()
        .map(Vec::as_slice)
        .chain(catalog.hubs.iter().map(|hub| &*hub.items));
    let posters = rows
        .take(FIRST_ROWS)
        .flat_map(|items| items.iter().take(FIRST_TILES))
        .filter_map(|item| {
            let (key, path) = item.poster();
            Some(ArtRequest {
                key: key.into(),
                kind: item.kind().media(),
                slot: ArtSlot::Tile,
                path: path?.into(),
                source: ArtSource::Server,
            })
        });
    let rooms = company.rooms.as_deref().unwrap_or_default();
    let is_here = |id| {
        rooms
            .iter()
            .any(|room| room.users.iter().any(|u| u.id == id))
    };
    let friends = company.friends.iter().flatten();
    let faces = friends
        .filter(|friend| is_here(friend.id))
        .filter_map(|friend| friend.thumb.as_ref())
        .chain(&session.user.thumb)
        // One that is not on disk would be asked of somebody.
        .filter(|thumb| session.has_face(thumb))
        .map(|thumb| ArtRequest {
            key: thumb.clone(),
            kind: MediaKind::Movie,
            slot: ArtSlot::Avatar,
            path: thumb.clone(),
            source: ArtSource::Public,
        });
    let wanted: Vec<_> = posters.chain(faces).collect();
    let rooms: Vec<_> = rooms
        .iter()
        .filter_map(|room| {
            let (_, key) = session.room_source(&room.source_uri).ok()?;
            Some((room.id.clone(), key.to_owned()))
        })
        .collect();
    let all = ArtworkCache::default();
    std::thread::scope(|scope| {
        let lanes = wanted.chunks(wanted.len().div_ceil(FIRST_LANES).max(1));
        let lanes: Vec<_> = lanes
            .map(|lane| scope.spawn(|| fetch(session, lane)))
            .chain([scope.spawn(|| fetch_room_posters(session, &rooms))])
            .collect();
        for lane in lanes {
            if let Ok(pictures) = lane.join() {
                all.extend(pictures);
            }
        }
    });
    // Nobody was asked for what is not there, so it is asked for as it is drawn.
    all.ask_again();
    all
}

/// Which server an image comes from.
#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) enum ArtSource {
    /// The connected server.
    Server,
    /// Another verified server, by machine identifier.
    Machine(String),
    /// A public image host: Watchlist posters and people's avatars.
    Public,
}

/// One image: the key it is stored under, the shape it takes, and where it is.
#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) struct ArtRequest {
    pub key: String,
    pub kind: MediaKind,
    pub slot: ArtSlot,
    pub path: String,
    pub source: ArtSource,
}

/// Cache key for a Discover title, whose ids are unrelated to the server's rating keys.
pub(crate) fn discover_key(id: &str) -> String {
    format!("discover:{id}")
}

pub(crate) fn from_server(
    session: &Session,
    kind: MediaKind,
    slot: ArtSlot,
    path: &str,
) -> crate::net::Result<Vec<u8>> {
    let (w, h) = Artwork::fetch_size(slot, kind);
    session.fetch_image(path, w, h, kind == MediaKind::LiveTv)
}

/// Loads a few images at a time. Failures keep their icon until they are asked for again.
pub(crate) fn fetch(session: &Session, requests: &[ArtRequest]) -> ArtworkCache {
    let server = |session: &Session, r: &ArtRequest| from_server(session, r.kind, r.slot, &r.path);
    fetch_from(requests, |r| match &r.source {
        ArtSource::Server => server(session, r),
        ArtSource::Machine(machine) => {
            let index = session.server_index(machine);
            server(
                &session.switched(index.ok_or(crate::net::Error::Discovery)?)?,
                r,
            )
        }
        ArtSource::Public => session.fetch_public_image(&r.path),
    })
}

/// [`fetch`] while there is no server: what is on public image hosts.
pub(crate) fn fetch_public(client: &Client, requests: &[ArtRequest]) -> ArtworkCache {
    fetch_from(requests, |r| client.public_image(&r.path))
}

fn fetch_from(
    requests: &[ArtRequest],
    image: impl Fn(&ArtRequest) -> crate::net::Result<Vec<u8>> + Sync,
) -> ArtworkCache {
    let image = &image;
    let mut failed = HashMap::new();
    std::thread::scope(|scope| {
        let downloads: Vec<_> = requests
            .iter()
            .map(|r| (r, scope.spawn(move || image(r))))
            .collect();
        for (request, download) in downloads {
            let stored = matches!(
                download.join(),
                Ok(Ok(bytes)) if insert_encoded(&request.key, request.slot, &bytes)
            );
            if !stored {
                failed.insert((request.key.clone(), request.slot), Some(Instant::now()));
            }
        }
    });
    ArtworkCache {
        asked: RefCell::new(failed),
        ..take_staged()
    }
}

fn fetch_batch(session: &Session, requests: &[(&str, MediaKind, ArtSlot, &String)]) {
    // Keep connections and buffered responses bounded even for large libraries.
    for batch in requests.chunks(4) {
        std::thread::scope(|scope| {
            let downloads: Vec<_> = batch
                .iter()
                .map(|&(item, kind, slot, path)| {
                    (
                        item,
                        slot,
                        scope.spawn(move || from_server(session, kind, slot, path)),
                    )
                })
                .collect();
            for (item, slot, download) in downloads {
                if let Ok(Ok(bytes)) = download.join() {
                    insert_encoded(item, slot, &bytes);
                }
            }
        });
    }
}

type V3 = [f32; 3];

fn rgb(c: Rgba8) -> V3 {
    [
        f32::from(c.r) / 255.0,
        f32::from(c.g) / 255.0,
        f32::from(c.b) / 255.0,
    ]
}

fn mix(a: V3, b: V3, t: f32) -> V3 {
    [
        a[0] + (b[0] - a[0]) * t,
        a[1] + (b[1] - a[1]) * t,
        a[2] + (b[2] - a[2]) * t,
    ]
}

fn add(a: V3, b: V3) -> V3 {
    [a[0] + b[0], a[1] + b[1], a[2] + b[2]]
}

fn scale(a: V3, k: f32) -> V3 {
    [a[0] * k, a[1] * k, a[2] * k]
}

fn to_u8(x: f32) -> u8 {
    (x.clamp(0.0, 1.0) * 255.0).round() as u8
}

fn smoothstep(e0: f32, e1: f32, x: f32) -> f32 {
    let t = ((x - e0) / (e1 - e0)).clamp(0.0, 1.0);
    t * t * (3.0 - 2.0 * t)
}

fn fnv1a(s: &str) -> u32 {
    s.bytes().fold(0x811C_9DC5_u32, |h, b| {
        (h ^ u32::from(b)).wrapping_mul(0x0100_0193)
    })
}

fn hash2(x: u32, y: u32, seed: u32) -> f32 {
    let mut h = x
        .wrapping_mul(0x8DA6_B343)
        .wrapping_add(y.wrapping_mul(0xD816_3841))
        .wrapping_add(seed.wrapping_mul(0xCB1A_B31F));
    h ^= h >> 13;
    h = h.wrapping_mul(0x5BD1_E995);
    h ^= h >> 15;
    (h & 0x00FF_FFFF) as f32 / 16_777_216.0
}

fn value_noise(x: f32, y: f32, seed: u32) -> f32 {
    let (xf, yf) = (x.floor(), y.floor());
    let (xi, yi) = (xf as i32 as u32, yf as i32 as u32);
    let (tx, ty) = (x - xf, y - yf);
    let (sx, sy) = (tx * tx * (3.0 - 2.0 * tx), ty * ty * (3.0 - 2.0 * ty));
    let a = hash2(xi, yi, seed);
    let b = hash2(xi.wrapping_add(1), yi, seed);
    let c = hash2(xi, yi.wrapping_add(1), seed);
    let d = hash2(xi.wrapping_add(1), yi.wrapping_add(1), seed);
    let top = a + (b - a) * sx;
    let bottom = c + (d - c) * sx;
    top + (bottom - top) * sy
}

fn fbm(x: f32, y: f32, seed: u32, octaves: u32) -> f32 {
    let (mut sum, mut amp, mut freq, mut norm) = (0.0, 0.5, 1.0, 0.0);
    for o in 0..octaves {
        sum += amp * value_noise(x * freq, y * freq, seed.wrapping_add(o * 101));
        norm += amp;
        amp *= 0.5;
        freq *= 2.0;
    }
    sum / norm
}

#[cfg(test)]
mod tests {
    use super::*;

    type TestResult = Result<(), Box<dyn std::error::Error>>;

    fn poster(key: &str) -> ArtRequest {
        ArtRequest {
            key: key.into(),
            kind: MediaKind::Movie,
            slot: ArtSlot::Tile,
            path: format!("/thumb/{key}"),
            source: ArtSource::Server,
        }
    }

    #[test]
    fn a_drawn_image_is_fetched_once_and_the_oldest_are_dropped() -> TestResult {
        let cache = ArtworkCache::default();
        let mut png = Cursor::new(vec![]);
        image::DynamicImage::new_rgb8(2, 3).write_to(&mut png, image::ImageFormat::Png)?;
        assert!(cache.want(poster("1")).is_none());
        assert!(cache.want(poster("1")).is_none());
        assert_eq!(cache.take_wanted(), [poster("1")]);
        for key in ["1", "2", "3"] {
            assert!(cache.insert_encoded(key, ArtSlot::Tile, png.get_ref()));
        }
        // 1 was drawn most recently, so 2 and 3 are older.
        cache.want(poster("2"));
        cache.want(poster("3"));
        assert!(cache.want(poster("1")).is_some());
        cache.take_wanted();
        // Room for one of these 2 by 3 images.
        cache.trim(2 * 3 * 4);
        assert!(cache.loaded("1", ArtSlot::Tile).is_some());
        assert!(cache.loaded("3", ArtSlot::Tile).is_none());
        // A dropped image can be asked for again.
        cache.want(poster("3"));
        assert_eq!(cache.take_wanted(), [poster("3")]);
        Ok(())
    }

    #[test]
    fn backdrops_are_bounded_by_the_memory_they_take() {
        let cache = ArtworkCache::default();
        let pixels = Pixels::from_rgba(1920, 1080, vec![0; 1920 * 1080 * 4]);
        for key in 0..100_u32 {
            let arrived = ArtworkCache::default();
            let image = Image {
                ink: None,
                pixels: pixels.clone(),
                drawn: Cell::new(0),
            };
            let key = (key.to_string(), ArtSlot::Backdrop);
            arrived.images.borrow_mut().insert(key, image);
            cache.extend(arrived);
            // Each title page draws its own.
            cache.clock.set(cache.clock.get() + 1);
        }
        let kept = cache.images.borrow().len();
        assert!(kept * 1920 * 1080 * 4 <= 256 << 20, "{kept} backdrops kept");
        assert!(cache.loaded("99", ArtSlot::Backdrop).is_some());
    }

    #[test]
    fn a_logo_says_which_ground_it_needs() {
        let logo = |ink: [u8; 4]| [ink, [0; 4], [0; 4], [0; 4]].concat();
        assert_eq!(Ink::of(&logo([10, 10, 40, 255])), Some(Ink::Dark));
        assert_eq!(Ink::of(&logo([250, 250, 250, 255])), Some(Ink::Light));
        // A square with its own ground, and one that nothing is drawn in.
        assert_eq!(Ink::of(&[10, 10, 40, 255].repeat(4)), None);
        assert_eq!(Ink::of(&[0; 16]), None);
    }

    #[test]
    fn plex_images_replace_fallbacks_and_survive_bad_responses()
    -> Result<(), Box<dyn std::error::Error>> {
        let state = crate::state::DesktopState::demo();
        let item = state.featured_item().ok_or("missing demo item")?;
        assert_eq!(pixels_for(item, ArtSlot::Tile).size(), (256, 384));
        for (width, format) in [
            (1, image::ImageFormat::Jpeg),
            (2, image::ImageFormat::Png),
            (3, image::ImageFormat::WebP),
        ] {
            let mut bytes = Cursor::new(Vec::new());
            image::DynamicImage::new_rgb8(width, 2).write_to(&mut bytes, format)?;
            assert!(insert_encoded(item.key(), ArtSlot::Tile, bytes.get_ref()));
            assert!(!insert_encoded(item.key(), ArtSlot::Tile, b"invalid"));
            let pixels = pixels_for(item, ArtSlot::Tile);
            assert_eq!(pixels.size(), (width, 2));
            assert_eq!(pixels.rgba().len(), width as usize * 2 * 4);
        }
        Ok(())
    }

    #[test]
    fn demo_titles_resolve_distinct_token_keyed_motifs() {
        let br = Artwork::new("movie-blade-runner-2049", MediaKind::Movie);
        assert_eq!(br.motif, Motif::NoirCity);
        assert_eq!(br.keys.key, DARK.accent);
        assert_eq!(
            Artwork::new("movie-dune-part-two", MediaKind::Movie).motif,
            Motif::DuneSun
        );
        assert_eq!(
            Artwork::new("movie-akira", MediaKind::Movie).motif,
            Motif::NeoBurst
        );
        assert_eq!(
            Artwork::new("live-ch-4-1", MediaKind::LiveTv).motif,
            Motif::Broadcast
        );
    }

    #[test]
    fn painted_art_is_opaque_varied_and_deterministic() {
        let art = Artwork::new("photo-kyoto-dusk", MediaKind::Photo);
        let a = art.paint_rgba(64, 48);
        assert_eq!(a.len(), 64 * 48 * 4);
        assert!(a.as_chunks::<4>().0.iter().all(|px| px[3] == 0xFF));
        let distinct: std::collections::HashSet<_> = a
            .as_chunks::<4>()
            .0
            .iter()
            .map(|px| (px[0], px[1], px[2]))
            .collect();
        assert!(
            distinct.len() > 200,
            "expected painterly variance, got {}",
            distinct.len()
        );
        assert_eq!(a, art.paint_rgba(64, 48));
    }

    #[test]
    fn tile_slots_follow_token_aspect_ratios() {
        assert_eq!(
            Artwork::slot_size(ArtSlot::Tile, MediaKind::Movie),
            (256, 384)
        );
        assert_eq!(Artwork::slot_size(ArtSlot::Tile, MediaKind::Tv), (256, 384));
        assert_eq!(
            Artwork::slot_size(ArtSlot::Tile, MediaKind::LiveTv),
            (384, 216)
        );
        assert_eq!(
            Artwork::slot_size(ArtSlot::Tile, MediaKind::Music),
            (384, 384)
        );
        assert_eq!(
            Artwork::slot_size(ArtSlot::Backdrop, MediaKind::Movie),
            (1024, 576)
        );
        assert_eq!(
            Artwork::fetch_size(ArtSlot::Backdrop, MediaKind::Tv),
            (1920, 1080)
        );
        assert_eq!(
            Artwork::fetch_size(ArtSlot::Tile, MediaKind::Movie),
            (256, 384)
        );
    }
}
