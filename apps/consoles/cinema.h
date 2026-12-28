/* Pure procedural artwork shared by the host renderer and the GX asset build. */
#ifndef MPX_CINEMA_H
#define MPX_CINEMA_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

static double clamp01(double v) {
  if (v < 0.0) {
    return 0.0;
  }
  if (v > 1.0) {
    return 1.0;
  }
  return v;
}

static double smoothstep(double e0, double e1, double x) {
  double t = clamp01((x - e0) / (e1 - e0));
  return t * t * (3.0 - 2.0 * t);
}

/* 4x4 Bayer ordered dithering offset in [-0.46875, +0.46875] LSB (+/- 1/255 ramp) */
static double bayer4x4_dither(int32_t x, int32_t y) {
  static const uint8_t k_bayer4[4][4] = {
      {0u, 8u, 2u, 10u},
      {12u, 4u, 14u, 6u},
      {3u, 11u, 1u, 9u},
      {15u, 7u, 13u, 5u},
  };
  uint32_t bx = (uint32_t)x & 3u;
  uint32_t by = (uint32_t)y & 3u;
  return ((double)k_bayer4[by][bx] + 0.5) / 16.0 - 0.5;
}

typedef struct RgbF {
  double r;
  double g;
  double b;
} RgbF;

static RgbF rgb_hex(uint32_t hex) {
  RgbF c;
  c.r = (double)((hex >> 16) & 0xFFu) / 255.0;
  c.g = (double)((hex >> 8) & 0xFFu) / 255.0;
  c.b = (double)(hex & 0xFFu) / 255.0;
  return c;
}

static RgbF rgb_lerp(RgbF a, RgbF b, double t) {
  t = clamp01(t);
  RgbF out;
  out.r = a.r + (b.r - a.r) * t;
  out.g = a.g + (b.g - a.g) * t;
  out.b = a.b + (b.b - a.b) * t;
  return out;
}

static RgbF rgb_add_glow(RgbF base, RgbF glow, double strength) {
  if (strength <= 0.0) {
    return base;
  }
  RgbF out;
  out.r = clamp01(base.r + glow.r * strength);
  out.g = clamp01(base.g + glow.g * strength);
  out.b = clamp01(base.b + glow.b * strength);
  return out;
}

static double hash2d(int32_t x, int32_t y, uint32_t seed) {
  uint32_t n = ((uint32_t)x * UINT32_C(374761393) +
                (uint32_t)y * UINT32_C(668265263)) ^
               (seed * UINT32_C(2246822519));
  n = (n ^ (n >> 13)) * UINT32_C(1274126177);
  n ^= (n >> 16);
  return (double)(n & 0xFFFFu) / 65535.0;
}

static double value_noise(double x, double y, uint32_t seed) {
  int32_t xi = (int32_t)floor(x);
  int32_t yi = (int32_t)floor(y);
  double xf = x - (double)xi;
  double yf = y - (double)yi;
  double u = xf * xf * (3.0 - 2.0 * xf);
  double v = yf * yf * (3.0 - 2.0 * yf);
  double a = hash2d(xi, yi, seed);
  double b = hash2d(xi + 1, yi, seed);
  double c = hash2d(xi, yi + 1, seed);
  double d = hash2d(xi + 1, yi + 1, seed);
  return (a + (b - a) * u) + ((c + (d - c) * u) - (a + (b - a) * u)) * v;
}

static double fbm(double x, double y, uint32_t seed) {
  double sum = 0.0;
  double amp = 0.5;
  double freq = 1.0;
  for (int i = 0; i < 4; ++i) {
    sum += value_noise(x * freq, y * freq, seed + (uint32_t)i * 19u) * amp;
    freq *= 2.05;
    amp *= 0.5;
  }
  return sum;
}

/* Soft studio poster synthesis per item ID */
static RgbF synth_cinema_pixel(uint32_t tex_id, bool is_video, bool is_backdrop,
                               double u, double v) {
  uint32_t base_id = is_backdrop ? (tex_id % 1000u) : tex_id;
  /* A bright sky and nothing in it, which shows every edge drawn over it. */
  if (base_id == 199u)
    return rgb_hex(0xF2F0EAu);

  /* --- 1. SOLARIS DRIFT: Hero Backdrop (1101), Video Frame, and Poster (101) --- */
  if (is_video || (is_backdrop && base_id == 101u) || base_id == 101u) {
    /* Deep obsidian/graphite cosmos -> cool silver-slate mist -> crisp white eclipse */
    RgbF sky_top = rgb_hex(0x07080Bu);
    RgbF sky_mid = rgb_hex(0x13161Du);
    RgbF slate_mist = rgb_hex(0x343D4Cu);
    RgbF silver_glow = rgb_hex(0xBCC8D8u);
    RgbF corona_hi = rgb_hex(0xF8FAFCu);

    double neb = fbm(u * 3.8 + 1.2, v * 2.6 + 0.5, 101u);
    RgbF col = rgb_lerp(sky_top, sky_mid, smoothstep(0.0, 0.55, v));
    col = rgb_lerp(col, slate_mist,
                   smoothstep(0.30, 0.85, v + (neb - 0.5) * 0.25) * 0.66);

    /* Sweeping diagonal cool silver cosmic mist band */
    double band_d = fabs((v - 0.58) + (u - 0.55) * 0.28 + (neb - 0.5) * 0.16);
    double band = exp(-band_d * band_d * 24.0);
    col = rgb_add_glow(col, silver_glow, band * 0.34);

    /* Planet & eclipse position tuned per aspect */
    double aspect = (is_video || is_backdrop) ? 1.85 : 0.68;
    double px = is_backdrop ? 0.74 : (is_video ? 0.68 : 0.52);
    double py = is_backdrop ? 0.44 : (is_video ? 0.46 : 0.39);
    double pr = is_backdrop ? 0.165 : (is_video ? 0.21 : 0.24);
    double dx = (u - px) * aspect;
    double dy = (v - py);
    double dist = sqrt(dx * dx + dy * dy);

    /* Radiant crisp white & silver eclipse corona behind planet */
    double sun_dx = (u - (px - 0.04)) * aspect;
    double sun_dy = (v - (py - 0.05));
    double sun_d = sqrt(sun_dx * sun_dx + sun_dy * sun_dy);
    col = rgb_add_glow(col, silver_glow, exp(-sun_d * 2.9) * (is_backdrop ? 0.64 : 0.74));
    col = rgb_add_glow(col, corona_hi, exp(-sun_d * 8.0) * (is_backdrop ? 0.54 : 0.70));

    /* Tilted orbital ring behind/front of planet */
    double rx = dx * 0.94 + dy * 0.34;
    double ry = (-dx * 0.34 + dy * 0.94) * 3.6;
    double rdist = sqrt(rx * rx + ry * ry);
    double ring = exp(-pow((rdist - pr * 1.62) * 14.0, 2.0)) *
                  (0.55 + 0.45 * sin(rdist * 45.0));
    double disc_mask = 1.0 - smoothstep(pr - 0.008, pr + 0.008, dist);
    if (dy <= 0.02) {
      col = rgb_add_glow(col, rgb_lerp(silver_glow, corona_hi, 0.45),
                         ring * 0.62 * (1.0 - disc_mask));
    }

    /* Smooth anti-aliased dark obsidian planet disc with illuminated silver-white crescent limb */
    if (disc_mask > 0.001) {
      double edge = smoothstep(pr - 0.045, pr, dist);
      double lit_side = clamp01((-dx * 0.65 - dy * 0.75) / (pr + 1e-4));
      RgbF planet_dark = rgb_hex(0x08090Cu);
      RgbF planet_lit = rgb_lerp(slate_mist, corona_hi, lit_side * lit_side);
      double shade = pow(lit_side, 2.2) * edge;
      RgbF pcol = rgb_lerp(planet_dark, planet_lit, shade * 0.92);
      col = rgb_lerp(col, pcol, disc_mask);
    }
    if (dy > 0.0) {
      col = rgb_add_glow(col, rgb_lerp(silver_glow, corona_hi, 0.45), ring * 0.60);
    }
    /* Atmospheric crisp white rim bloom around planet silhouette */
    double rim = exp(-pow((dist - pr) * 18.0, 2.0));
    col = rgb_add_glow(col, corona_hi, rim * 0.42);

    /* Silhouetted obsidian/graphite orbital horizon ridge at bottom */
    double ridge_h = (is_video || is_backdrop)
                         ? (0.82 - 0.06 * sin(u * 5.2 + 0.8) - 0.04 * neb)
                         : (0.76 - 0.08 * sin(u * 4.5 + 1.1) - 0.05 * neb);
    if (v > ridge_h) {
      double blend_r = smoothstep(ridge_h, ridge_h + 0.025, v);
      RgbF sil = rgb_lerp(rgb_hex(0x090A0Du), rgb_hex(0x161920u),
                          exp(-(v - ridge_h) * 14.0));
      col = rgb_lerp(col, sil, blend_r);
    }

    /* Smooth silhouetted explorer spacecraft in live video preview */
    if (is_video) {
      double sx = (u - 0.28) * 1.85;
      double sy = (v - 0.56);
      double hull = fabs(sy + sx * 0.12) - 0.024 * (1.0 - clamp01(fabs(sx) * 4.2));
      double ship_m = (1.0 - smoothstep(-0.008, 0.008, hull)) *
                      (1.0 - smoothstep(0.19, 0.22, fabs(sx)));
      col = rgb_lerp(col, rgb_hex(0x0A0B0Eu), ship_m);
      double eng = sqrt((u - 0.165) * (u - 0.165) * 3.4 + (v - 0.575) * (v - 0.575));
      col = rgb_add_glow(col, rgb_hex(0xDCE8FFu), exp(-eng * 24.0) * 0.85);
    }

    /* Soft atmospheric starfield bokeh in upper sky (keep clear of top border on video) */
    double st_n = value_noise(u * 24.0, v * 16.0, 777u);
    if (st_n > 0.84 && v > 0.08 && v < 0.64 && dist > pr * 1.15) {
      double sparkle = smoothstep(0.84, 0.98, st_n) * (1.0 - v * 1.25);
      col = rgb_add_glow(col, corona_hi, sparkle * 0.56);
    }
    return col;
  }

  /* --- 2. GLASS HARBOR (102): Misty Teal Fjord & Golden Lighthouse Beam --- */
  if (base_id == 102u) {
    RgbF sky_top = rgb_hex(0x0A1B24u);
    RgbF mist = rgb_hex(0x1E4B58u);
    RgbF water = rgb_hex(0x0B222Cu);
    RgbF beam_col = rgb_hex(0xF7CF6Eu);
    double fog = fbm(u * 4.0, v * 3.0, 102u);

    RgbF col = v < 0.62
                   ? rgb_lerp(sky_top, mist, smoothstep(0.0, 0.65, v) * (0.7 + 0.3 * fog))
                   : rgb_lerp(rgb_hex(0x163A46u), water, smoothstep(0.62, 1.0, v));

    /* Sweeping lighthouse searchlight cone from (0.64, 0.34) toward upper-left */
    double lx = u - 0.64;
    double ly = v - 0.34;
    double ldist = sqrt(lx * lx + ly * ly);
    double ang = atan2(ly, lx);
    double beam1 = exp(-pow((ang + 2.75) * 4.2, 2.0)) * exp(-ldist * 1.2);
    double beam2 = exp(-pow((ang - 0.35) * 5.0, 2.0)) * exp(-ldist * 1.8);
    col = rgb_add_glow(col, beam_col, (beam1 * 0.72 + beam2 * 0.45));
    col = rgb_add_glow(col, rgb_hex(0xFFF6D6u), exp(-ldist * 14.0) * 1.1);

    /* Lighthouse tower & headland silhouette */
    if (v > 0.34 && v < 0.64) {
      double tw = 0.028 + (v - 0.34) * 0.07;
      if (fabs(u - 0.64) < tw) {
        col = rgb_hex(0x081118u);
      }
    }
    double rock = 0.64 - 0.08 * exp(-pow((u - 0.68) * 3.8, 2.0)) - 0.03 * fog;
    if (v > rock && v < 0.68) {
      col = rgb_hex(0x070E14u);
    }

    /* Shimmering golden lighthouse reflection in water */
    if (v >= 0.62) {
      double wave = sin(v * 68.0 + fog * 6.0) * 0.5 + 0.5;
      double refl = exp(-pow((u - 0.64) * 7.5, 2.0)) * (1.0 - (v - 0.62) * 1.8);
      col = rgb_add_glow(col, beam_col, refl * (0.35 + 0.45 * wave));
    }
    return col;
  }

  /* --- 3. KESTREL RUN (103): Fiery Sunset Canyon & Jet Contrails --- */
  if (base_id == 103u) {
    RgbF top = rgb_hex(0x28102Cu);
    RgbF mid = rgb_hex(0xB8322Eu);
    RgbF low = rgb_hex(0xF59F38u);
    double cl = fbm(u * 3.5, v * 4.0, 103u);

    RgbF col = v < 0.45 ? rgb_lerp(top, mid, smoothstep(0.0, 0.48, v))
                        : rgb_lerp(mid, low, smoothstep(0.42, 0.78, v));
    col = rgb_add_glow(col, rgb_hex(0xFFD984u),
                       exp(-pow(u - 0.48, 2.0) * 5.0 - pow(v - 0.64, 2.0) * 12.0) * 0.85);
    col = rgb_lerp(col, rgb_hex(0x52182Eu), (cl - 0.5) * 0.25);

    /* Twin diagonal jet contrails streaking upward */
    double c1 = fabs((v - 0.54) + (u - 0.22) * 0.68);
    double c2 = fabs((v - 0.60) + (u - 0.26) * 0.68);
    if (u > 0.12 && u < 0.88) {
      col = rgb_add_glow(col, rgb_hex(0xFFF2D6u), exp(-c1 * c1 * 2400.0) * 0.78);
      col = rgb_add_glow(col, rgb_hex(0xFFE0A8u), exp(-c2 * c2 * 2600.0) * 0.65);
    }

    /* Dramatic layered red-rock canyon mesas */
    double m1 = 0.68 - 0.14 * smoothstep(0.18, 0.28, u) * (1.0 - smoothstep(0.48, 0.56, u))
                     - 0.11 * smoothstep(0.68, 0.78, u);
    double m2 = 0.78 - 0.09 * sin(u * 7.2 + 0.4) - 0.04 * cl;
    if (v > m1) {
      col = rgb_lerp(col, rgb_hex(0x36141Cu), smoothstep(m1, m1 + 0.02, v));
    }
    if (v > m2) {
      col = rgb_lerp(col, rgb_hex(0x14090Eu), smoothstep(m2, m2 + 0.02, v));
    }
    return col;
  }

  /* --- 4. AUTUMN SIGNAL (104): Copper Forest Twilight & Radio Beacon --- */
  if (base_id == 104u) {
    RgbF sky0 = rgb_hex(0x1E1A2Eu);
    RgbF sky1 = rgb_hex(0x8E4A2Au);
    RgbF sky2 = rgb_hex(0xE09C52u);
    double mist = fbm(u * 3.0, v * 3.2, 104u);

    RgbF col = v < 0.42 ? rgb_lerp(sky0, sky1, smoothstep(0.0, 0.45, v))
                        : rgb_lerp(sky1, sky2, smoothstep(0.38, 0.72, v));
    /* Low golden setting sun */
    double sd = sqrt(pow((u - 0.36) * 0.7, 2.0) + pow(v - 0.56, 2.0));
    col = rgb_add_glow(col, rgb_hex(0xFFF0C4u), exp(-sd * 8.0) * 0.9);
    col = rgb_add_glow(col, rgb_hex(0xF5B83Du), exp(-sd * 3.0) * 0.45);

    /* Layered misty pine ridges */
    double r1 = 0.60 + 0.06 * sin(u * 5.0 + 0.5) + 0.03 * mist;
    double r2 = 0.72 - 0.05 * cos(u * 6.5) + 0.04 * mist;
    double r3 = 0.82 + 0.04 * sin(u * 9.0 + 1.2);
    if (v > r1) {
      col = rgb_lerp(col, rgb_hex(0x452422u), smoothstep(r1, r1 + 0.03, v) * 0.85);
    }
    if (v > r2) {
      col = rgb_lerp(col, rgb_hex(0x281518u), smoothstep(r2, r2 + 0.02, v) * 0.92);
    }
    /* Radio tower silhouette on right hill */
    if (v > 0.30 && v < r2 + 0.06) {
      double tw = 0.008 + (v - 0.30) * 0.045;
      if (fabs(u - 0.72) < tw) {
        col = rgb_hex(0x160D12u);
      }
    }
    double bd = sqrt(pow((u - 0.72) * 0.7, 2.0) + pow(v - 0.30, 2.0));
    col = rgb_add_glow(col, rgb_hex(0xFF6444u), exp(-bd * 18.0) * 0.95);
    if (v > r3) {
      col = rgb_lerp(col, rgb_hex(0x120B0Eu), smoothstep(r3, r3 + 0.02, v));
    }
    return col;
  }

  /* --- 5. COBALT EXPRESS (105): Midnight Alpine Viaduct & Glowing Train --- */
  if (base_id == 105u) {
    RgbF top = rgb_hex(0x091228u);
    RgbF mid = rgb_hex(0x1B3560u);
    RgbF glow = rgb_hex(0x4C79B8u);
    double n = fbm(u * 3.6, v * 3.0, 105u);

    RgbF col = rgb_lerp(top, mid, smoothstep(0.0, 0.72, v));
    col = rgb_add_glow(col, glow, (n - 0.35) * 0.35 * (1.0 - v));

    /* Snow-dusted alpine peaks */
    double peak = 0.44 + 0.14 * fabs(sin(u * 4.8 + 0.3)) - 0.05 * n;
    if (v > peak) {
      double snow = exp(-(v - peak) * 28.0);
      RgbF mtn = rgb_lerp(rgb_hex(0x111E38u), rgb_hex(0x7DA2D4u), snow * 0.55);
      col = rgb_lerp(col, mtn, smoothstep(peak, peak + 0.018, v));
    }

    /* Arched stone viaduct across middle */
    if (v > 0.62 && v < 0.84) {
      double arch_x = fmod(u * 4.5, 1.0) - 0.5;
      double arch_y = (v - 0.70) / 0.14;
      bool in_arch = (arch_y > 0.0) && (arch_x * arch_x * 6.5 + (arch_y - 1.0) * (arch_y - 1.0) < 0.92);
      if (!in_arch) {
        col = rgb_hex(0x0B1222u);
      }
    }

    /* Warm golden illuminated train windows gliding across the viaduct */
    if (v > 0.585 && v < 0.622) {
      col = rgb_hex(0x0B101Eu);
      double win = fmod(u * 16.0, 1.0);
      if (win > 0.25 && win < 0.75 && v > 0.594 && v < 0.614) {
        col = rgb_hex(0xFFD57Au);
      }
    }
    double tglow = exp(-pow((v - 0.605) * 14.0, 2.0));
    col = rgb_add_glow(col, rgb_hex(0xF5B83Du), tglow * 0.42);
    if (v > 0.84) {
      col = rgb_lerp(rgb_hex(0x081020u), rgb_hex(0x162646u),
                     exp(-pow((v - 0.84) * 6.0, 2.0)) * 0.5);
    }
    return col;
  }

  /* --- 6. NORTH STAR 77 (106): Arctic Emerald & Violet Aurora Fjord --- */
  if (base_id == 106u) {
    RgbF top = rgb_hex(0x070E20u);
    RgbF bot = rgb_hex(0x0C1E30u);
    double n = fbm(u * 4.2, v * 2.5, 106u);
    RgbF col = rgb_lerp(top, bot, smoothstep(0.0, 0.7, v));

    /* Undulating emerald-cyan & violet aurora curtains */
    double wave1 = 0.34 + 0.12 * sin(u * 6.2 + n * 2.4);
    double wave2 = 0.24 + 0.10 * cos(u * 5.0 - n * 2.0);
    double a1 = exp(-pow((v - wave1) * 7.5, 2.0)) * (0.6 + 0.4 * sin(u * 22.0 + n * 5.0));
    double a2 = exp(-pow((v - wave2) * 8.5, 2.0));
    col = rgb_add_glow(col, rgb_hex(0x3DD68Cu), a1 * 0.82);
    col = rgb_add_glow(col, rgb_hex(0x9E7BFFu), a2 * 0.55);

    /* Dark polar fjord peaks & reflected emerald sheen */
    double mtn = 0.66 - 0.12 * exp(-pow((u - 0.25) * 4.2, 2.0))
                      - 0.15 * exp(-pow((u - 0.78) * 3.8, 2.0));
    if (v > mtn && v < 0.74) {
      col = rgb_hex(0x070E18u);
    } else if (v >= 0.74) {
      double ref_a = exp(-pow((v - 0.82) * 6.0, 2.0)) * (0.5 + 0.5 * sin(v * 50.0));
      col = rgb_add_glow(rgb_hex(0x081422u), rgb_hex(0x3DD68Cu), ref_a * 0.38);
    }
    return col;
  }

  /* --- 7. TV SHOWS (201..206) & OTHER MEDIA FAMILIES (301+, 401+, 501+) --- */
  uint32_t band = base_id / 100u;
  uint32_t idx = base_id % 100u;
  double n = fbm(u * 3.5 + (double)idx * 0.7, v * 3.0 + (double)band, base_id + 11u);

  static const uint32_t k_palettes[6][3] = {
      {0x0D142Cu, 0x264478u, 0x62C8FFu}, /* 0: Orbital cyan-indigo */
      {0x28121Eu, 0x8C382Cu, 0xF0A064u}, /* 1: Red Mesa terracotta */
      {0x10122Au, 0x3D2058u, 0xE664B4u}, /* 2: Night Shift neon violet */
      {0x0E1D2Cu, 0x28485Eu, 0xF5B83Du}, /* 3: Fjord Watch slate-amber */
      {0x0E2220u, 0x244C44u, 0xE6C26Au}, /* 4: Signal Corps olive-brass */
      {0x141028u, 0x38285Eu, 0xB49CFFu}, /* 5: Citadel Nine indigo */
  };
  size_t pi = (size_t)((idx + band * 2u) % 6u);
  RgbF c0 = rgb_hex(k_palettes[pi][0]);
  RgbF c1 = rgb_hex(k_palettes[pi][1]);
  RgbF c2 = rgb_hex(k_palettes[pi][2]);

  RgbF col = rgb_lerp(c0, c1, smoothstep(0.0, 0.78, v + (n - 0.5) * 0.25));
  double gx = 0.30 + 0.40 * ((double)(idx % 3u) * 0.5);
  double gy = 0.36 + 0.14 * ((double)(idx % 2u));
  double gd = sqrt(pow((u - gx) * 0.85, 2.0) + pow(v - gy, 2.0));
  col = rgb_add_glow(col, c2, exp(-gd * 3.2) * 0.72);

  /* Architectural horizon or planetary arc silhouette for cohesive studio poster look */
  double sil_y = 0.72 + 0.08 * sin(u * (4.0 + (double)(idx % 3u)) + (double)idx) - 0.04 * n;
  if (v > sil_y) {
    col = rgb_lerp(col, rgb_hex(0x0B0C14u), smoothstep(sil_y, sil_y + 0.025, v));
  }
  return col;
}

#endif
