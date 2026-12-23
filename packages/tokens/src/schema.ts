/**
 * Multiplex token model: parses a DTCG document into a strictly typed `Multiplex` value and
 * enforces the design invariants every target relies on (contrast, Tier 4 safety, coverage).
 */
import { Color } from "./color.ts";
import { type CubicBezier, Easing } from "./easing.ts";
import { Dtcg, type DtcgError, type Token, type TokenType, isRecord } from "./dtcg.ts";
import { Result } from "./result.ts";

export const TIERS = ["tier1", "tier2", "tier3", "tier4"] as const;
export type Tier = (typeof TIERS)[number];

export const PRIMITIVES = ["Tile", "Shelf", "Hero", "Sheet", "Frame", "Transport", "Room"] as const;

export const TYPE_ROLES = ["display", "title", "body", "caption", "overline"] as const;
export type TypeRole = (typeof TYPE_ROLES)[number];

const STATES = ["syncActive", "host", "warning", "offline", "live"] as const;
type State = (typeof STATES)[number];

export const TEXT_LEVELS = ["primary", "secondary", "tertiary"] as const;
type TextLevel = (typeof TEXT_LEVELS)[number];

/** WCAG 2.x AA thresholds. */
export const AA_TEXT = 4.5;
const AA_NON_TEXT = 3;
/** Smallest caption a TV tier may render (10-foot UI). */
const TV_MIN_CAPTION_PX = 20;
/** Minimum alpha for white secondary text on the dark palette ("70%+ white"). */
const DARK_SECONDARY_MIN_ALPHA = 0.7;

export type Aspect = { readonly w: number; readonly h: number };

export type Palette = {
  readonly canvas: Color;
  readonly surface: readonly [Color, Color, Color, Color];
  readonly text: Readonly<Record<TextLevel, Color>>;
  readonly accent: { readonly base: Color; readonly on: Color; readonly glow: Color };
  readonly state: Readonly<Record<State, Color>> & { readonly on: Color };
};

export type TierCapabilities = {
  readonly blur: boolean;
  readonly alphaLayers: boolean;
  readonly springs: boolean;
  readonly shadows: boolean;
  readonly lightMode: boolean;
  readonly maxTexKb: number;
  readonly safeAreaPct: number;
  readonly logicalWidth: number;
  readonly logicalHeight: number;
  readonly minStrokePx: number;
  readonly postersPerShelf: number;
  readonly posterWidth: number;
  readonly posterHeight: number;
  readonly posterGapPx: number;
};

export type Rect = {
  readonly x: number;
  readonly y: number;
  readonly w: number;
  readonly h: number;
};

export type Multiplex = {
  readonly color: { readonly dark: Palette; readonly light: Palette };
  readonly typography: {
    readonly fontFamily: {
      readonly display: ReadonlyArray<string>;
      readonly text: ReadonlyArray<string>;
    };
    readonly sizeVh: Readonly<Record<TypeRole, number>>;
    readonly minTextPx: Readonly<Record<Tier, number>>;
    readonly weight: Readonly<Record<Tier, number>>;
  };
  readonly focus: {
    readonly scale: number;
    readonly hoverScale: number;
    readonly outlineWidthPx: number;
    readonly glowRadiusPx: number;
    readonly outlineColor: Color;
    readonly glowColor: Color;
  };
  readonly motion: {
    readonly spring: { readonly response: number; readonly damping: number };
    readonly eased: {
      readonly liftMs: number;
      readonly sheetMs: number;
      readonly easing: CubicBezier;
    };
  };
  readonly primitive: {
    readonly Tile: {
      readonly radiusPx: number;
      readonly poster: Aspect;
      readonly still: Aspect;
      readonly channel: Aspect;
      readonly album: Aspect;
      readonly photo: Aspect;
    };
    readonly Shelf: {
      readonly peekFraction: number;
      readonly epgRow: {
        readonly slotMinutes: number;
        readonly rowHeightVh: number;
        readonly channelColumnPct: number;
        readonly nowLineWidthPx: number;
      };
    };
    readonly Hero: {
      readonly backdrop: Aspect;
      readonly heightVh: number;
      readonly scrimOpacity: number;
      readonly logoMaxWidthPct: number;
    };
    readonly Sheet: {
      readonly radiusPx: number;
      readonly maxHeightPct: number;
      readonly scrimOpacity: number;
      readonly lightbox: { readonly standard: Aspect; readonly wide: Aspect };
    };
    readonly Frame: {
      readonly gridColumns: number;
      readonly gridColumnsSd: number;
      readonly ambientTint: number;
      readonly contentInsetPx: number;
      readonly railItemPx: number;
      readonly menuWidthPx: number;
      readonly menuItemHeightPx: number;
      readonly tabHeightPx: number;
      readonly shelfTopPx: number;
      readonly copyMaxWidthPx: number;
      readonly stillWidthPx: number;
      readonly avatarPx: number;
      readonly actionButtonPx: number;
      readonly panelWidthPx: number;
    };
    readonly Transport: {
      readonly barHeightVh: number;
      readonly scrubberHeightPx: number;
      readonly miniPlayer: { readonly heightVh: number; readonly artwork: Aspect };
    };
    readonly Room: {
      readonly seats: { readonly max: number; readonly avatarVh: number };
    };
  };
  readonly tier: Readonly<Record<Tier, TierCapabilities>>;
};

export const MEDIA = ["movies", "tv", "liveTv", "music", "photos", "watchTogether"] as const;
export type Media = (typeof MEDIA)[number];

/** Which primitive variants serve each media type, with the aspect each must have. */
export const MEDIA_COVERAGE: Readonly<
  Record<Media, ReadonlyArray<{ readonly path: string; readonly aspect: Aspect | undefined }>>
> = {
  movies: [
    { path: "primitive.Tile.poster", aspect: { w: 2, h: 3 } },
    { path: "primitive.Hero.backdrop", aspect: { w: 16, h: 9 } },
  ],
  tv: [
    { path: "primitive.Tile.poster", aspect: { w: 2, h: 3 } },
    { path: "primitive.Tile.still", aspect: { w: 16, h: 9 } },
  ],
  liveTv: [
    { path: "primitive.Tile.channel", aspect: { w: 16, h: 9 } },
    { path: "primitive.Shelf.epgRow", aspect: undefined },
  ],
  music: [
    { path: "primitive.Tile.album", aspect: { w: 1, h: 1 } },
    { path: "primitive.Transport.miniPlayer.artwork", aspect: { w: 1, h: 1 } },
  ],
  photos: [
    { path: "primitive.Tile.photo", aspect: { w: 4, h: 3 } },
    { path: "primitive.Sheet.lightbox.standard", aspect: { w: 4, h: 3 } },
    { path: "primitive.Sheet.lightbox.wide", aspect: { w: 16, h: 9 } },
  ],
  watchTogether: [{ path: "primitive.Room.seats", aspect: undefined }],
};

// ---------------------------------------------------------------------------
// Errors

export type InvariantViolation = {
  readonly kind: "InvariantViolation";
  /** Stable rule id, e.g. `contrast.text`, `tier4.safeArea`. */
  readonly rule: string;
  /** Token path(s) involved. */
  readonly path: string;
  readonly message: string;
};

export type SchemaError = DtcgError | InvariantViolation;

const violation = (rule: string, path: string, message: string): InvariantViolation => ({
  kind: "InvariantViolation",
  rule,
  path,
  message,
});

const dtcgError = (path: string, message: string): DtcgError => ({
  kind: "DtcgError",
  path,
  message,
});

/** One line per error, suitable for CLI output. */
export const formatSchemaError = (error: SchemaError): string =>
  error.kind === "DtcgError"
    ? `[dtcg] ${error.path}: ${error.message}`
    : `[${error.rule}] ${error.path}: ${error.message}`;

// ---------------------------------------------------------------------------
// Decoding

/**
 * Reads typed tokens by path, accumulating every error instead of stopping at the first.
 * On a failed read it returns a neutral placeholder so decoding can continue; `decode` only
 * returns the model when no error was recorded, so placeholders never escape.
 */
class Reader {
  readonly errors: SchemaError[] = [];
  private readonly consumed = new Set<string>();

  constructor(private readonly tokens: ReadonlyMap<string, Token>) {}

  private take(path: string, type: TokenType): Token | undefined {
    const token = this.tokens.get(path);
    this.consumed.add(path);
    if (token === undefined) {
      this.errors.push(dtcgError(path, `missing required ${type} token`));
      return undefined;
    }
    if (token.type !== type) {
      this.errors.push(dtcgError(path, `expected $type ${type}, found ${token.type}`));
      return undefined;
    }
    return token;
  }

  private fail<T>(path: string, message: string, placeholder: T): T {
    this.errors.push(dtcgError(path, message));
    return placeholder;
  }

  number(path: string): number {
    const token = this.take(path, "number");
    if (token === undefined) return 0;
    return typeof token.value === "number" && Number.isFinite(token.value)
      ? token.value
      : this.fail(path, `expected a finite number, found ${JSON.stringify(token.value)}`, 0);
  }

  integer(path: string): number {
    const n = this.number(path);
    return Number.isInteger(n) ? n : this.fail(path, `expected an integer, found ${n}`, 0);
  }

  boolean(path: string): boolean {
    const token = this.take(path, "boolean");
    if (token === undefined) return false;
    return typeof token.value === "boolean"
      ? token.value
      : this.fail(path, `expected true or false, found ${JSON.stringify(token.value)}`, false);
  }

  private unitValue(path: string, type: "dimension" | "duration", unit: "px" | "ms"): number {
    const token = this.take(path, type);
    if (token === undefined) return 0;
    const v = token.value;
    if (
      !isRecord(v) ||
      typeof v["value"] !== "number" ||
      !Number.isInteger(v["value"]) ||
      v["unit"] !== unit
    ) {
      return this.fail(
        path,
        `expected { "value": <integer>, "unit": "${unit}" }, found ${JSON.stringify(v)}`,
        0,
      );
    }
    return v["value"];
  }

  px(path: string): number {
    return this.unitValue(path, "dimension", "px");
  }

  ms(path: string): number {
    return this.unitValue(path, "duration", "ms");
  }

  fontWeight(path: string): number {
    const token = this.take(path, "fontWeight");
    if (token === undefined) return 400;
    const v = token.value;
    return typeof v === "number" && Number.isInteger(v) && v >= 1 && v <= 1000
      ? v
      : this.fail(path, `expected an integer weight in 1..1000, found ${JSON.stringify(v)}`, 400);
  }

  fontFamily(path: string): ReadonlyArray<string> {
    const token = this.take(path, "fontFamily");
    if (token === undefined) return [];
    const v = token.value;
    if (typeof v === "string" && v.length > 0) return [v];
    if (
      Array.isArray(v) &&
      v.length > 0 &&
      v.every((f): f is string => typeof f === "string" && f.length > 0)
    ) {
      return v;
    }
    return this.fail(
      path,
      `expected a non-empty family name or list, found ${JSON.stringify(v)}`,
      [],
    );
  }

  cubicBezier(path: string): CubicBezier {
    const placeholder: CubicBezier = [0, 0, 1, 1];
    const token = this.take(path, "cubicBezier");
    if (token === undefined) return placeholder;
    const v = token.value;
    if (!Array.isArray(v) || v.length !== 4) {
      return this.fail(path, `expected [x1, y1, x2, y2], found ${JSON.stringify(v)}`, placeholder);
    }
    const [x1, y1, x2, y2] = v;
    if (
      typeof x1 !== "number" ||
      typeof y1 !== "number" ||
      typeof x2 !== "number" ||
      typeof y2 !== "number" ||
      ![x1, y1, x2, y2].every(Number.isFinite)
    ) {
      return this.fail(
        path,
        `control points must be finite numbers, found ${JSON.stringify(v)}`,
        placeholder,
      );
    }
    if (x1 < 0 || x1 > 1 || x2 < 0 || x2 > 1) {
      return this.fail(path, `x1 and x2 must be within 0..1, found ${x1} and ${x2}`, placeholder);
    }
    return [x1, y1, x2, y2];
  }

  color(path: string): Color {
    const placeholder: Color = { r: 0, g: 0, b: 0, alpha: 1 };
    const token = this.take(path, "color");
    if (token === undefined) return placeholder;
    const v = token.value;
    if (!isRecord(v)) {
      return this.fail(
        path,
        `expected a DTCG color object, found ${JSON.stringify(v)}`,
        placeholder,
      );
    }
    if (v["colorSpace"] !== "srgb") {
      return this.fail(
        path,
        `only colorSpace "srgb" is supported, found ${JSON.stringify(v["colorSpace"])}`,
        placeholder,
      );
    }
    const components = v["components"];
    if (
      !Array.isArray(components) ||
      components.length !== 3 ||
      !components.every((c): c is number => typeof c === "number" && c >= 0 && c <= 1)
    ) {
      return this.fail(
        path,
        `components must be three numbers in 0..1, found ${JSON.stringify(components)}`,
        placeholder,
      );
    }
    const alpha = v["alpha"] ?? 1;
    if (typeof alpha !== "number" || alpha < 0 || alpha > 1) {
      return this.fail(
        path,
        `alpha must be a number in 0..1, found ${JSON.stringify(alpha)}`,
        placeholder,
      );
    }
    const [r = 0, g = 0, b = 0] = components;
    const color: Color = { r, g, b, alpha };
    const hex = v["hex"];
    if (hex !== undefined) {
      const expected = Color.toHex({ ...color, alpha: 1 });
      if (typeof hex !== "string" || hex.toLowerCase() !== expected) {
        return this.fail(
          path,
          `hex ${JSON.stringify(hex)} disagrees with components (${expected})`,
          placeholder,
        );
      }
    }
    return color;
  }

  aspect(path: string): Aspect {
    const w = this.number(`${path}.w`);
    const h = this.number(`${path}.h`);
    if (!Number.isInteger(w) || !Number.isInteger(h) || w <= 0 || h <= 0) {
      return this.fail(path, `aspect must be positive integers, found ${w}:${h}`, { w: 1, h: 1 });
    }
    return { w, h };
  }

  perTier<T>(path: string, read: (path: string) => T): Record<Tier, T> {
    return {
      tier1: read(`${path}.tier1`),
      tier2: read(`${path}.tier2`),
      tier3: read(`${path}.tier3`),
      tier4: read(`${path}.tier4`),
    };
  }

  /** Report tokens present in the document that the schema never read (typos, stale tokens). */
  reportUnknown(): void {
    for (const path of this.tokens.keys()) {
      if (!this.consumed.has(path))
        this.errors.push(dtcgError(path, "unknown token; not part of the Multiplex schema"));
    }
  }
}

const readPalette = (r: Reader, p: string): Palette => ({
  canvas: r.color(`${p}.canvas`),
  surface: [
    r.color(`${p}.surface.level1`),
    r.color(`${p}.surface.level2`),
    r.color(`${p}.surface.level3`),
    r.color(`${p}.surface.level4`),
  ],
  text: {
    primary: r.color(`${p}.text.primary`),
    secondary: r.color(`${p}.text.secondary`),
    tertiary: r.color(`${p}.text.tertiary`),
  },
  accent: {
    base: r.color(`${p}.accent.base`),
    on: r.color(`${p}.accent.on`),
    glow: r.color(`${p}.accent.glow`),
  },
  state: {
    syncActive: r.color(`${p}.state.syncActive`),
    host: r.color(`${p}.state.host`),
    warning: r.color(`${p}.state.warning`),
    offline: r.color(`${p}.state.offline`),
    live: r.color(`${p}.state.live`),
    on: r.color(`${p}.state.on`),
  },
});

const readTier = (r: Reader, p: string): TierCapabilities => ({
  blur: r.boolean(`${p}.blur`),
  alphaLayers: r.boolean(`${p}.alphaLayers`),
  springs: r.boolean(`${p}.springs`),
  shadows: r.boolean(`${p}.shadows`),
  lightMode: r.boolean(`${p}.lightMode`),
  maxTexKb: r.integer(`${p}.maxTexKb`),
  safeAreaPct: r.number(`${p}.safeAreaPct`),
  logicalWidth: r.px(`${p}.logicalWidth`),
  logicalHeight: r.px(`${p}.logicalHeight`),
  minStrokePx: r.px(`${p}.minStrokePx`),
  postersPerShelf: r.number(`${p}.postersPerShelf`),
  posterWidth: r.px(`${p}.posterWidth`),
  posterHeight: r.px(`${p}.posterHeight`),
  posterGapPx: r.px(`${p}.posterGapPx`),
});

const read = (r: Reader): Multiplex => ({
  color: { dark: readPalette(r, "color.dark"), light: readPalette(r, "color.light") },
  typography: {
    fontFamily: {
      display: r.fontFamily("typography.fontFamily.display"),
      text: r.fontFamily("typography.fontFamily.text"),
    },
    sizeVh: {
      display: r.number("typography.sizeVh.display"),
      title: r.number("typography.sizeVh.title"),
      body: r.number("typography.sizeVh.body"),
      caption: r.number("typography.sizeVh.caption"),
      overline: r.number("typography.sizeVh.overline"),
    },
    minTextPx: r.perTier("typography.minTextPx", (p) => r.px(p)),
    weight: r.perTier("typography.weight", (p) => r.fontWeight(p)),
  },
  focus: {
    scale: r.number("focus.scale"),
    hoverScale: r.number("focus.hoverScale"),
    outlineWidthPx: r.px("focus.outlineWidthPx"),
    glowRadiusPx: r.px("focus.glowRadiusPx"),
    outlineColor: r.color("focus.outlineColor"),
    glowColor: r.color("focus.glowColor"),
  },
  motion: {
    spring: {
      response: r.number("motion.spring.response"),
      damping: r.number("motion.spring.damping"),
    },
    eased: {
      liftMs: r.ms("motion.eased.liftMs"),
      sheetMs: r.ms("motion.eased.sheetMs"),
      easing: r.cubicBezier("motion.eased.easing"),
    },
  },
  primitive: {
    Tile: {
      radiusPx: r.px("primitive.Tile.radiusPx"),
      poster: r.aspect("primitive.Tile.poster"),
      still: r.aspect("primitive.Tile.still"),
      channel: r.aspect("primitive.Tile.channel"),
      album: r.aspect("primitive.Tile.album"),
      photo: r.aspect("primitive.Tile.photo"),
    },
    Shelf: {
      peekFraction: r.number("primitive.Shelf.peekFraction"),
      epgRow: {
        slotMinutes: r.integer("primitive.Shelf.epgRow.slotMinutes"),
        rowHeightVh: r.number("primitive.Shelf.epgRow.rowHeightVh"),
        channelColumnPct: r.number("primitive.Shelf.epgRow.channelColumnPct"),
        nowLineWidthPx: r.px("primitive.Shelf.epgRow.nowLineWidthPx"),
      },
    },
    Hero: {
      backdrop: r.aspect("primitive.Hero.backdrop"),
      heightVh: r.number("primitive.Hero.heightVh"),
      scrimOpacity: r.number("primitive.Hero.scrimOpacity"),
      logoMaxWidthPct: r.number("primitive.Hero.logoMaxWidthPct"),
    },
    Sheet: {
      radiusPx: r.px("primitive.Sheet.radiusPx"),
      maxHeightPct: r.number("primitive.Sheet.maxHeightPct"),
      scrimOpacity: r.number("primitive.Sheet.scrimOpacity"),
      lightbox: {
        standard: r.aspect("primitive.Sheet.lightbox.standard"),
        wide: r.aspect("primitive.Sheet.lightbox.wide"),
      },
    },
    Frame: {
      gridColumns: r.number("primitive.Frame.gridColumns"),
      gridColumnsSd: r.number("primitive.Frame.gridColumnsSd"),
      ambientTint: r.number("primitive.Frame.ambientTint"),
      contentInsetPx: r.px("primitive.Frame.contentInsetPx"),
      railItemPx: r.px("primitive.Frame.railItemPx"),
      menuWidthPx: r.px("primitive.Frame.menuWidthPx"),
      menuItemHeightPx: r.px("primitive.Frame.menuItemHeightPx"),
      tabHeightPx: r.px("primitive.Frame.tabHeightPx"),
      shelfTopPx: r.px("primitive.Frame.shelfTopPx"),
      copyMaxWidthPx: r.px("primitive.Frame.copyMaxWidthPx"),
      stillWidthPx: r.px("primitive.Frame.stillWidthPx"),
      avatarPx: r.px("primitive.Frame.avatarPx"),
      actionButtonPx: r.px("primitive.Frame.actionButtonPx"),
      panelWidthPx: r.px("primitive.Frame.panelWidthPx"),
    },
    Transport: {
      barHeightVh: r.number("primitive.Transport.barHeightVh"),
      scrubberHeightPx: r.px("primitive.Transport.scrubberHeightPx"),
      miniPlayer: {
        heightVh: r.number("primitive.Transport.miniPlayer.heightVh"),
        artwork: r.aspect("primitive.Transport.miniPlayer.artwork"),
      },
    },
    Room: {
      seats: {
        max: r.integer("primitive.Room.seats.max"),
        avatarVh: r.number("primitive.Room.seats.avatarVh"),
      },
    },
  },
  tier: r.perTier("tier", (p) => readTier(r, p)),
});

// ---------------------------------------------------------------------------
// Derived values shared by invariants and compilers

/** Overscan-safe rectangle in logical pixels. Insets are split evenly across opposite edges. */
export const safeRect = (caps: TierCapabilities): Rect => {
  const insetW = (caps.logicalWidth * caps.safeAreaPct) / 100;
  const insetH = (caps.logicalHeight * caps.safeAreaPct) / 100;
  return {
    x: insetW / 2,
    y: insetH / 2,
    w: caps.logicalWidth - insetW,
    h: caps.logicalHeight - insetH,
  };
};

/** Resolved text size in px for a tier: max(vh * logicalHeight / 100, minTextPx), rounded. */
export const resolvedTextPx = (m: Multiplex, tier: Tier, role: TypeRole): number =>
  Math.max(
    Math.round((m.typography.sizeVh[role] * m.tier[tier].logicalHeight) / 100),
    m.typography.minTextPx[tier],
  );

/** Visible shelf width: whole posters with trailing gaps plus the fractional peek. */
export const shelfWidth = (caps: TierCapabilities): number => {
  const whole = Math.floor(caps.postersPerShelf);
  const peek = caps.postersPerShelf - whole;
  return whole * (caps.posterWidth + caps.posterGapPx) + peek * caps.posterWidth;
};

/** Bytes per texel the tier uploads: RGB565 without alpha layers, RGBA8 otherwise. */
const bytesPerTexel = (caps: TierCapabilities): number => (caps.alphaLayers ? 4 : 2);

// ---------------------------------------------------------------------------
// Invariants

const fmt = (n: number): string => (Number.isInteger(n) ? String(n) : n.toFixed(2));

const checkPalette = (name: "dark" | "light", p: Palette, out: InvariantViolation[]): void => {
  const base = `color.${name}`;
  const backgrounds: ReadonlyArray<readonly [string, Color]> = [
    ["canvas", p.canvas],
    ["surface.level1", p.surface[0]],
    ["surface.level2", p.surface[1]],
    ["surface.level3", p.surface[2]],
    ["surface.level4", p.surface[3]],
  ];
  for (const [bgName, bg] of backgrounds) {
    if (!Color.isOpaque(bg))
      out.push(
        violation("opaque.background", `${base}.${bgName}`, "backgrounds must be fully opaque"),
      );
  }
  for (const level of TEXT_LEVELS) {
    for (const [bgName, bg] of backgrounds) {
      const ratio = Color.contrast(p.text[level], bg);
      if (ratio < AA_TEXT) {
        out.push(
          violation(
            "contrast.text",
            `${base}.text.${level}`,
            `contrast ${fmt(ratio)}:1 over ${bgName} is below WCAG AA ${AA_TEXT}:1; raise alpha or adjust ${bgName}`,
          ),
        );
      }
    }
  }
  const accentOn = Color.contrast(p.accent.on, p.accent.base);
  if (accentOn < AA_TEXT) {
    out.push(
      violation(
        "contrast.onAccent",
        `${base}.accent.on`,
        `contrast ${fmt(accentOn)}:1 on accent.base is below ${AA_TEXT}:1`,
      ),
    );
  }
  const fills: ReadonlyArray<readonly [string, Color]> = [
    ["accent.base", p.accent.base],
    ...STATES.map((s): readonly [string, Color] => [`state.${s}`, p.state[s]]),
  ];
  for (const [fillName, fill] of fills) {
    if (!Color.isOpaque(fill))
      out.push(violation("opaque.fill", `${base}.${fillName}`, "fills must be fully opaque"));
    const vsCanvas = Color.contrast(fill, p.canvas);
    if (vsCanvas < AA_NON_TEXT) {
      out.push(
        violation(
          "contrast.nonText",
          `${base}.${fillName}`,
          `contrast ${fmt(vsCanvas)}:1 against canvas is below WCAG ${AA_NON_TEXT}:1`,
        ),
      );
    }
  }
  for (const s of STATES) {
    const ratio = Color.contrast(p.state.on, p.state[s]);
    if (ratio < AA_TEXT) {
      out.push(
        violation(
          "contrast.onState",
          `${base}.state.on`,
          `contrast ${fmt(ratio)}:1 on state.${s} is below ${AA_TEXT}:1`,
        ),
      );
    }
  }
};

const checkTier = (m: Multiplex, tier: Tier, out: InvariantViolation[]): void => {
  const caps = m.tier[tier];
  const p = `tier.${tier}`;
  const insetW = (caps.logicalWidth * caps.safeAreaPct) / 100;
  const insetH = (caps.logicalHeight * caps.safeAreaPct) / 100;
  if (!Number.isInteger(insetW / 2) || !Number.isInteger(insetH / 2)) {
    out.push(
      violation(
        "tier.safeArea",
        `${p}.safeAreaPct`,
        `${caps.safeAreaPct}% of ${caps.logicalWidth}x${caps.logicalHeight} gives per-edge insets ${insetW / 2}x${insetH / 2}; both must be whole pixels`,
      ),
    );
  }
  if (caps.safeAreaPct < 0 || caps.safeAreaPct >= 50) {
    out.push(
      violation(
        "tier.safeArea",
        `${p}.safeAreaPct`,
        `must be within 0..50, found ${caps.safeAreaPct}`,
      ),
    );
  }
  const poster = m.primitive.Tile.poster;
  if (caps.posterWidth * poster.h !== caps.posterHeight * poster.w) {
    out.push(
      violation(
        "tier.posterAspect",
        `${p}.posterWidth`,
        `${caps.posterWidth}x${caps.posterHeight} does not match Tile.poster ${poster.w}:${poster.h}`,
      ),
    );
  }
  const peek = caps.postersPerShelf - Math.floor(caps.postersPerShelf);
  if (Math.abs(peek - m.primitive.Shelf.peekFraction) > 1e-9) {
    out.push(
      violation(
        "tier.shelfPeek",
        `${p}.postersPerShelf`,
        `fractional part ${fmt(peek)} must equal Shelf.peekFraction ${m.primitive.Shelf.peekFraction}`,
      ),
    );
  }
  const safe = safeRect(caps);
  const shelf = shelfWidth(caps);
  if (shelf > safe.w) {
    out.push(
      violation(
        "tier.shelfFit",
        `${p}.postersPerShelf`,
        `shelf needs ${fmt(shelf)}px but safe width is ${safe.w}px`,
      ),
    );
  }
  const liftedHeight = caps.posterHeight * m.focus.scale + 2 * m.focus.outlineWidthPx;
  if (liftedHeight > safe.h) {
    out.push(
      violation(
        "tier.liftFit",
        `${p}.posterHeight`,
        `lifted poster is ${fmt(liftedHeight)}px tall; safe height is ${safe.h}px`,
      ),
    );
  }
  const texBytes = caps.posterWidth * caps.posterHeight * bytesPerTexel(caps);
  if (texBytes > caps.maxTexKb * 1024) {
    out.push(
      violation(
        "tier.textureBudget",
        `${p}.maxTexKb`,
        `poster texture needs ${texBytes} bytes; budget is ${caps.maxTexKb * 1024}`,
      ),
    );
  }
  if (m.focus.outlineWidthPx < caps.minStrokePx) {
    out.push(
      violation(
        "tier.stroke",
        "focus.outlineWidthPx",
        `${m.focus.outlineWidthPx}px is thinner than ${tier} minStrokePx ${caps.minStrokePx}`,
      ),
    );
  }
  if (m.primitive.Transport.scrubberHeightPx < caps.minStrokePx) {
    out.push(
      violation(
        "tier.stroke",
        "primitive.Transport.scrubberHeightPx",
        `${m.primitive.Transport.scrubberHeightPx}px is thinner than ${tier} minStrokePx`,
      ),
    );
  }
  if (m.primitive.Shelf.epgRow.nowLineWidthPx < caps.minStrokePx) {
    out.push(
      violation(
        "tier.stroke",
        "primitive.Shelf.epgRow.nowLineWidthPx",
        `${m.primitive.Shelf.epgRow.nowLineWidthPx}px is thinner than ${tier} minStrokePx`,
      ),
    );
  }
  if (caps.blur && !caps.alphaLayers) {
    out.push(violation("tier.capabilities", `${p}.blur`, "blur requires alphaLayers"));
  }
  if (caps.shadows && !caps.alphaLayers) {
    out.push(violation("tier.capabilities", `${p}.shadows`, "shadows require alphaLayers"));
  }
  if (tier !== "tier1") {
    if (caps.lightMode)
      out.push(
        violation("tier.darkOnly", `${p}.lightMode`, "TV tiers (tier2-tier4) are dark-only"),
      );
    if (caps.minStrokePx < 2)
      out.push(
        violation(
          "tier.stroke",
          `${p}.minStrokePx`,
          "TV tiers need minStrokePx >= 2 to survive interlacing",
        ),
      );
    const caption = resolvedTextPx(m, tier, "caption");
    if (caption < TV_MIN_CAPTION_PX) {
      out.push(
        violation(
          "typography.tvCaption",
          `typography.minTextPx.${tier}`,
          `caption resolves to ${caption}px; TV minimum is ${TV_MIN_CAPTION_PX}px`,
        ),
      );
    }
  }
};

/** Check every Multiplex design invariant. Returns all violations (empty when valid). */
export const checkInvariants = (m: Multiplex): ReadonlyArray<InvariantViolation> => {
  const out: InvariantViolation[] = [];
  checkPalette("dark", m.color.dark, out);
  checkPalette("light", m.color.light, out);

  const secondary = m.color.dark.text.secondary;
  const white = Color.toRgba8({ ...secondary, alpha: 1 });
  if (
    white.r !== 255 ||
    white.g !== 255 ||
    white.b !== 255 ||
    secondary.alpha < DARK_SECONDARY_MIN_ALPHA
  ) {
    out.push(
      violation(
        "text.darkSecondary",
        "color.dark.text.secondary",
        `must be white at >= ${DARK_SECONDARY_MIN_ALPHA * 100}% alpha, found ${Color.toHex(secondary)}`,
      ),
    );
  }
  for (let i = 1; i < m.color.dark.surface.length; i++) {
    const lower = m.color.dark.surface[i - 1];
    const upper = m.color.dark.surface[i];
    if (
      lower !== undefined &&
      upper !== undefined &&
      Color.luminance(upper) <= Color.luminance(lower)
    ) {
      out.push(
        violation(
          "surface.ladder",
          `color.dark.surface.level${i + 1}`,
          `must be lighter than level${i}`,
        ),
      );
    }
  }
  const focusBackdrops: ReadonlyArray<readonly [string, Color]> = [
    ["canvas", m.color.dark.canvas],
    ...m.color.dark.surface.map((c, i): readonly [string, Color] => [`surface.level${i + 1}`, c]),
  ];
  for (const [name, c] of focusBackdrops) {
    const ratio = Color.contrast(m.focus.outlineColor, c);
    if (ratio < AA_NON_TEXT) {
      out.push(
        violation(
          "contrast.focus",
          "focus.outlineColor",
          `contrast ${fmt(ratio)}:1 over ${name} is below ${AA_NON_TEXT}:1`,
        ),
      );
    }
  }

  const sizes = TYPE_ROLES.map((role) => m.typography.sizeVh[role]);
  for (let i = 1; i < sizes.length; i++) {
    const prev = sizes[i - 1] ?? 0;
    const cur = sizes[i] ?? 0;
    if (cur <= 0 || cur >= prev) {
      out.push(
        violation(
          "typography.scale",
          `typography.sizeVh.${TYPE_ROLES[i]}`,
          `must be positive and smaller than ${TYPE_ROLES[i - 1]}`,
        ),
      );
    }
  }
  for (let i = 1; i < TIERS.length; i++) {
    const prevTier = TIERS[i - 1];
    const curTier = TIERS[i];
    if (
      prevTier !== undefined &&
      curTier !== undefined &&
      m.typography.weight[curTier] < m.typography.weight[prevTier]
    ) {
      out.push(
        violation(
          "typography.weight",
          `typography.weight.${curTier}`,
          `must not be lighter than ${prevTier}`,
        ),
      );
    }
  }

  const { scale, hoverScale } = m.focus;
  if (!(hoverScale > 1 && scale > hoverScale)) {
    out.push(
      violation(
        "focus.scale",
        "focus.scale",
        `require 1 < hoverScale (${hoverScale}) < scale (${scale})`,
      ),
    );
  }

  const { response, damping } = m.motion.spring;
  if (response <= 0 || damping <= 0 || damping > 1) {
    out.push(
      violation(
        "motion.spring",
        "motion.spring",
        `require response > 0 and 0 < damping <= 1, found ${response}, ${damping}`,
      ),
    );
  }
  if (m.motion.eased.liftMs <= 0 || m.motion.eased.sheetMs < m.motion.eased.liftMs) {
    out.push(violation("motion.eased", "motion.eased", "require 0 < liftMs <= sheetMs"));
  }
  const lut = Easing.lut(m.motion.eased.easing);
  if (lut.some((v, i) => i > 0 && v < (lut[i - 1] ?? 0))) {
    out.push(
      violation(
        "motion.easingMonotonic",
        "motion.eased.easing",
        "curve must be monotonic so the baked LUT never moves backwards",
      ),
    );
  }
  for (const tier of TIERS) {
    if (m.tier[tier].springs && tier !== "tier1" && tier !== "tier2") {
      out.push(
        violation(
          "motion.springTiers",
          `tier.${tier}.springs`,
          "springs are reserved for tier1-tier2",
        ),
      );
    }
  }

  const aspects: Readonly<Record<string, Aspect>> = {
    "primitive.Tile.poster": m.primitive.Tile.poster,
    "primitive.Tile.still": m.primitive.Tile.still,
    "primitive.Tile.channel": m.primitive.Tile.channel,
    "primitive.Tile.album": m.primitive.Tile.album,
    "primitive.Tile.photo": m.primitive.Tile.photo,
    "primitive.Hero.backdrop": m.primitive.Hero.backdrop,
    "primitive.Sheet.lightbox.standard": m.primitive.Sheet.lightbox.standard,
    "primitive.Sheet.lightbox.wide": m.primitive.Sheet.lightbox.wide,
    "primitive.Transport.miniPlayer.artwork": m.primitive.Transport.miniPlayer.artwork,
  };
  for (const media of MEDIA) {
    for (const { path, aspect } of MEDIA_COVERAGE[media]) {
      if (aspect === undefined) continue;
      const actual = aspects[path];
      if (actual === undefined || actual.w * aspect.h !== actual.h * aspect.w) {
        out.push(
          violation(
            "coverage.aspect",
            path,
            `${media} requires ${aspect.w}:${aspect.h}, found ${actual === undefined ? "nothing" : `${actual.w}:${actual.h}`}`,
          ),
        );
      }
    }
  }

  for (const tier of TIERS) checkTier(m, tier, out);

  const t4 = m.tier.tier4;
  if (t4.logicalWidth !== 640 || t4.logicalHeight !== 480) {
    out.push(
      violation(
        "tier4.resolution",
        "tier.tier4",
        `must target 640x480, found ${t4.logicalWidth}x${t4.logicalHeight}`,
      ),
    );
  }
  const t4Safe = safeRect(t4);
  if (t4Safe.x < 0 || t4Safe.y < 0 || t4Safe.x + t4Safe.w > 640 || t4Safe.y + t4Safe.h > 480) {
    out.push(
      violation("tier4.safeArea", "tier.tier4.safeAreaPct", "safe rect must lie inside 640x480"),
    );
  }
  if (t4.alphaLayers || t4.blur || t4.springs) {
    out.push(
      violation(
        "tier4.capabilities",
        "tier.tier4",
        "tier4 renders opaque RGB565 without blur or springs",
      ),
    );
  }
  return out;
};

/** Decode a DTCG document into the typed model without checking design invariants. */
const decode = (document: unknown): Result<Multiplex, ReadonlyArray<SchemaError>> => {
  const flat = Dtcg.flatten(document);
  if (!flat.ok) return flat;
  const reader = new Reader(flat.value);
  const model = read(reader);
  reader.reportUnknown();
  return reader.errors.length > 0 ? Result.err(reader.errors) : Result.ok(model);
};

/** Decode and validate. The only entry point compilers should use. */
export const parse = (document: unknown): Result<Multiplex, ReadonlyArray<SchemaError>> => {
  const decoded = decode(document);
  if (!decoded.ok) return decoded;
  const violations = checkInvariants(decoded.value);
  return violations.length > 0 ? Result.err(violations) : decoded;
};

/** Parse JSON text (e.g. the contents of `multiplex.tokens.json`). */
export const parseJson = (text: string): Result<Multiplex, ReadonlyArray<SchemaError>> => {
  let document: unknown;
  try {
    document = JSON.parse(text);
  } catch (cause) {
    const message = cause instanceof Error ? cause.message : String(cause);
    return Result.err([dtcgError("<root>", `invalid JSON: ${message}`)]);
  }
  return parse(document);
};
