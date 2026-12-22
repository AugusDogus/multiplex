import { describe, expect, test } from "bun:test";
import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { Color } from "./color.ts";
import { TARGETS, type TargetFileName, compile } from "./compile.ts";
import { Dtcg } from "./dtcg.ts";
import { Easing, LUT_MAX, LUT_SIZE } from "./easing.ts";
import {
  AA_TEXT,
  MEDIA,
  MEDIA_COVERAGE,
  PRIMITIVES,
  type SchemaError,
  TEXT_LEVELS,
  TIERS,
  TYPE_ROLES,
  parse,
  parseJson,
  resolvedTextPx,
  safeRect,
  shelfWidth,
} from "./schema.ts";
import { SOURCE_PATH } from "./targets/shared.ts";

const repoRoot = join(import.meta.dir, "..", "..", "..");
const specText = await Bun.file(join(repoRoot, SOURCE_PATH)).text();
const specJson: unknown = JSON.parse(specText);

const isMutable = (v: unknown): v is Record<string, unknown> =>
  typeof v === "object" && v !== null && !Array.isArray(v);

/** Deep-clone the spec and replace (or delete, with `undefined`) the node at a dot path. */
const mutate = (path: string, value: unknown): unknown => {
  const doc: unknown = structuredClone(specJson);
  const keys = path.split(".");
  const last = keys.pop() ?? "";
  let node: unknown = doc;
  for (const key of keys) {
    if (!isMutable(node)) throw new Error(`test setup: ${path} is not an object path`);
    node = node[key];
  }
  if (!isMutable(node)) throw new Error(`test setup: parent of ${path} is not an object`);
  if (value === undefined) delete node[last];
  else node[last] = value;
  return doc;
};

const parsed = parse(specJson);
if (!parsed.ok)
  throw new Error(`spec must be valid for this suite:\n${JSON.stringify(parsed.error, null, 2)}`);
const multiplex = parsed.value;

const errorsOf = (doc: unknown): ReadonlyArray<SchemaError> => {
  const result = parse(doc);
  return result.ok ? [] : result.error;
};
const rulesOf = (doc: unknown): ReadonlyArray<string> =>
  errorsOf(doc).map((e) => (e.kind === "DtcgError" ? `dtcg:${e.path}` : e.rule));

const srgb = (hex: string, alpha = 1) => {
  const h = hex.replace("#", "");
  const components = [0, 2, 4].map(
    (i) => Math.round((Number.parseInt(h.slice(i, i + 2), 16) / 255) * 10000) / 10000,
  );
  return { $value: { colorSpace: "srgb", components, alpha, hex: `#${h.toLowerCase()}` } };
};

/** Delimiter balance after stripping comments and string literals: a cheap syntax smoke test. */
const balanced = (source: string): boolean => {
  const stripped = source
    .replace(/\/\*[\s\S]*?\*\//g, "")
    .replace(/\/\/.*$/gm, "")
    .replace(/"(?:\\.|[^"\\])*"/g, '""');
  const pairs: Readonly<Record<string, string>> = { ")": "(", "]": "[", "}": "{" };
  const stack: string[] = [];
  for (const ch of stripped) {
    if (ch === "(" || ch === "[" || ch === "{") stack.push(ch);
    else if (ch === ")" || ch === "]" || ch === "}") {
      if (stack.pop() !== pairs[ch]) return false;
    }
  }
  return stack.length === 0;
};

describe("Color", () => {
  test("WCAG contrast matches reference values", () => {
    const black = { r: 0, g: 0, b: 0, alpha: 1 };
    const white = { r: 1, g: 1, b: 1, alpha: 1 };
    expect(Color.contrast(white, black)).toBeCloseTo(21, 5);
    expect(Color.contrast(black, black)).toBeCloseTo(1, 5);
    // #767676 on white is the canonical "just passes AA" gray (4.54:1).
    const gray = { r: 0x76 / 255, g: 0x76 / 255, b: 0x76 / 255, alpha: 1 };
    expect(Color.contrast(gray, white)).toBeCloseTo(4.54, 2);
  });

  test("translucent foregrounds are composited before measuring", () => {
    const canvas = multiplex.color.dark.canvas;
    const halfWhite = { r: 1, g: 1, b: 1, alpha: 0.5 };
    const opaque = Color.over(halfWhite, canvas);
    expect(Color.isOpaque(opaque)).toBe(true);
    expect(Color.contrast(halfWhite, canvas)).toBeCloseTo(Color.contrast(opaque, canvas), 10);
  });

  test("RGB565 packing round-trips primaries and the canvas within quantization", () => {
    expect(Color.toRgb565({ r: 1, g: 1, b: 1, alpha: 1 })).toBe(0xffff);
    expect(Color.toRgb565({ r: 1, g: 0, b: 0, alpha: 1 })).toBe(0xf800);
    expect(Color.toRgb565({ r: 0, g: 1, b: 0, alpha: 1 })).toBe(0x07e0);
    expect(Color.toRgb565({ r: 0, g: 0, b: 1, alpha: 1 })).toBe(0x001f);
    const canvas = Color.toRgba8(multiplex.color.dark.canvas);
    const back = Color.toRgba8(Color.fromRgb565(Color.toRgb565(multiplex.color.dark.canvas)));
    expect(Math.abs(back.r - canvas.r)).toBeLessThanOrEqual(4);
    expect(Math.abs(back.g - canvas.g)).toBeLessThanOrEqual(2);
    expect(Math.abs(back.b - canvas.b)).toBeLessThanOrEqual(4);
  });
});

describe("DTCG reader", () => {
  test("inherits $type from groups and resolves aliases", () => {
    const result = Dtcg.flatten({
      a: { $type: "number", one: { $value: 1 } },
      b: { $type: "number", $value: "{a.one}" },
    });
    expect(result.ok && result.value.get("b")).toEqual({ path: "b", type: "number", value: 1 });
  });

  test("reports alias cycles, dangling aliases, and untyped tokens", () => {
    const result = Dtcg.flatten({
      x: { $type: "number", $value: "{y}" },
      y: { $type: "number", $value: "{x}" },
      dangling: { $type: "number", $value: "{nope}" },
      untyped: { $value: 3 },
    });
    expect(result.ok).toBe(false);
    const messages = result.ok ? [] : result.error.map((e) => e.message);
    expect(messages.some((m) => m.includes("alias cycle"))).toBe(true);
    expect(messages.some((m) => m.includes("{nope} does not reference a token"))).toBe(true);
    expect(messages.some((m) => m.includes("no $type"))).toBe(true);
  });

  test("rejects aliases whose type disagrees with the declaring token", () => {
    const result = Dtcg.flatten({
      a: { $type: "number", $value: 1 },
      b: { $type: "boolean", $value: "{a}" },
    });
    expect(result.ok).toBe(false);
  });
});

describe("Multiplex token spec", () => {
  test("parses and satisfies every invariant", () => {
    expect(parsed.ok).toBe(true);
  });

  test("defines all six primitives and all four tiers", () => {
    expect(Object.keys(multiplex.primitive).toSorted()).toEqual([...PRIMITIVES].toSorted());
    expect(Object.keys(multiplex.tier).toSorted()).toEqual([...TIERS].toSorted());
  });

  test("pins the core Multiplex token values", () => {
    expect(Color.toHex(multiplex.color.dark.canvas)).toBe("#0a0a0a");
    expect(Color.toHex(multiplex.color.dark.accent.base)).toBe("#f5f5f5");
    expect(Color.toHex(multiplex.color.light.accent.base)).toBe("#171717");
    expect(multiplex.typography.sizeVh).toEqual({
      display: 6,
      title: 3.6,
      body: 2.6,
      caption: 2.1,
      overline: 1.8,
    });
    expect(multiplex.typography.weight).toEqual({ tier1: 400, tier2: 500, tier3: 500, tier4: 600 });
    expect(multiplex.typography.fontFamily.display.slice(0, 2)).toEqual(["Geist", "Inter Display"]);
    expect(multiplex.focus).toMatchObject({ scale: 1.08, hoverScale: 1.04, outlineWidthPx: 3 });
    expect(multiplex.focus.outlineColor).toEqual(multiplex.color.dark.accent.base);
    expect(multiplex.motion.spring).toEqual({ response: 0.35, damping: 0.85 });
    expect(multiplex.motion.eased).toEqual({
      liftMs: 160,
      sheetMs: 220,
      easing: [0.22, 1, 0.36, 1],
    });
    expect(TIERS.map((t) => multiplex.tier[t].springs)).toEqual([true, true, false, false]);
  });

  test("covers Movies, TV, Live TV, Music, Photos, and Watch Together with the right aspects", () => {
    expect(Object.keys(MEDIA_COVERAGE).toSorted()).toEqual([...MEDIA].toSorted());
    const { Tile, Sheet, Transport } = multiplex.primitive;
    expect(Tile.poster).toEqual({ w: 2, h: 3 });
    expect(Tile.still).toEqual({ w: 16, h: 9 });
    expect(Tile.channel).toEqual({ w: 16, h: 9 });
    expect(Tile.album).toEqual({ w: 1, h: 1 });
    expect(Tile.photo).toEqual({ w: 4, h: 3 });
    expect(Sheet.lightbox).toEqual({ standard: { w: 4, h: 3 }, wide: { w: 16, h: 9 } });
    expect(Transport.miniPlayer.artwork).toEqual({ w: 1, h: 1 });
    expect(multiplex.primitive.Room.seats.max).toBeGreaterThan(0);
  });

  test("every text level reaches WCAG AA over canvas and every surface in both palettes", () => {
    for (const palette of [multiplex.color.dark, multiplex.color.light]) {
      for (const level of TEXT_LEVELS) {
        for (const bg of [palette.canvas, ...palette.surface]) {
          expect(Color.contrast(palette.text[level], bg)).toBeGreaterThanOrEqual(AA_TEXT);
        }
      }
    }
    expect(multiplex.color.dark.text.secondary.alpha).toBeGreaterThanOrEqual(0.7);
  });

  test("Tier 4 is a centered 592x444 safe area inside 640x480 with 2px strokes and 4.5 posters", () => {
    const t4 = multiplex.tier.tier4;
    expect([t4.logicalWidth, t4.logicalHeight]).toEqual([640, 480]);
    expect(safeRect(t4)).toEqual({ x: 24, y: 18, w: 592, h: 444 });
    expect(t4.minStrokePx).toBeGreaterThanOrEqual(2);
    expect([t4.postersPerShelf, t4.posterWidth, t4.posterHeight]).toEqual([4.5, 112, 168]);
    expect(shelfWidth(t4)).toBeLessThanOrEqual(592);
    expect({
      blur: t4.blur,
      alphaLayers: t4.alphaLayers,
      springs: t4.springs,
      shadows: t4.shadows,
    }).toEqual({
      blur: false,
      alphaLayers: false,
      springs: false,
      shadows: false,
    });
  });

  test("TV tiers never render text below a 20px caption and keep the scale monotonic", () => {
    for (const tier of TIERS) {
      const sizes = TYPE_ROLES.map((role) => resolvedTextPx(multiplex, tier, role));
      expect(sizes).toEqual(sizes.toSorted((a, b) => b - a));
      if (tier !== "tier1")
        expect(resolvedTextPx(multiplex, tier, "caption")).toBeGreaterThanOrEqual(20);
    }
  });

  test("only Tier 1 offers light mode", () => {
    expect(TIERS.filter((t) => multiplex.tier[t].lightMode)).toEqual(["tier1"]);
  });
});

describe("invariant enforcement", () => {
  const cases: ReadonlyArray<readonly [string, unknown, string]> = [
    [
      "dim secondary text",
      mutate("color.dark.text.secondary", srgb("#FFFFFF", 0.3)),
      "contrast.text",
    ],
    [
      "non-white dark secondary",
      mutate("color.dark.text.secondary", srgb("#E0E0E0", 0.9)),
      "text.darkSecondary",
    ],
    [
      "low-contrast light tertiary",
      mutate("color.light.text.tertiary", srgb("#0B0B0E", 0.3)),
      "contrast.text",
    ],
    ["unreadable badge label", mutate("color.dark.state.on", srgb("#FFFFFF")), "contrast.onState"],
    [
      "invisible state fill",
      mutate("color.dark.state.offline", srgb("#1A1A1F")),
      "contrast.nonText",
    ],
    [
      "translucent surface",
      mutate("color.dark.surface.level2", srgb("#1A1A21", 0.5)),
      "opaque.background",
    ],
    [
      "tier4 1px strokes",
      mutate("tier.tier4.minStrokePx", { $type: "dimension", $value: { value: 1, unit: "px" } }),
      "tier.stroke",
    ],
    [
      "tier4 uneven safe area",
      mutate("tier.tier4.safeAreaPct", { $type: "number", $value: 7 }),
      "tier.safeArea",
    ],
    [
      "tier4 not 480p",
      mutate("tier.tier4.logicalWidth", { $type: "dimension", $value: { value: 720, unit: "px" } }),
      "tier4.resolution",
    ],
    [
      "tier4 alpha layers",
      mutate("tier.tier4.alphaLayers", { $type: "boolean", $value: true }),
      "tier4.capabilities",
    ],
    [
      "overfull shelf",
      mutate("tier.tier4.posterGapPx", { $type: "dimension", $value: { value: 40, unit: "px" } }),
      "tier.shelfFit",
    ],
    [
      "poster off 2:3",
      mutate("tier.tier3.posterHeight", { $type: "dimension", $value: { value: 260, unit: "px" } }),
      "tier.posterAspect",
    ],
    [
      "texture over budget",
      mutate("tier.tier4.maxTexKb", { $type: "number", $value: 16 }),
      "tier.textureBudget",
    ],
    [
      "light mode on TV",
      mutate("tier.tier2.lightMode", { $type: "boolean", $value: true }),
      "tier.darkOnly",
    ],
    [
      "springs on tier3",
      mutate("tier.tier3.springs", { $type: "boolean", $value: true }),
      "motion.springTiers",
    ],
    [
      "shadows without alpha",
      mutate("tier.tier3.alphaLayers", { $type: "boolean", $value: false }),
      "tier.capabilities",
    ],
    [
      "small TV caption",
      mutate("typography.minTextPx.tier3", { $value: { value: 12, unit: "px" } }),
      "typography.tvCaption",
    ],
    ["inverted scale", mutate("typography.sizeVh.caption", { $value: 3 }), "typography.scale"],
    ["lighter TV weight", mutate("typography.weight.tier4", { $value: 400 }), "typography.weight"],
    [
      "hover above focus",
      mutate("focus.hoverScale", { $type: "number", $value: 1.1 }),
      "focus.scale",
    ],
    ["poster not 2:3", mutate("primitive.Tile.poster.h", { $value: 4 }), "coverage.aspect"],
    ["album not square", mutate("primitive.Tile.album.w", { $value: 4 }), "coverage.aspect"],
    [
      "non-monotonic easing",
      mutate("motion.eased.easing", { $type: "cubicBezier", $value: [0.5, 2, 0.5, -1] }),
      "motion.easingMonotonic",
    ],
    [
      "overdamped spring",
      mutate("motion.spring.damping", { $type: "number", $value: 1.5 }),
      "motion.spring",
    ],
  ];

  for (const [name, doc, rule] of cases) {
    test(`rejects ${name} (${rule})`, () => {
      expect(rulesOf(doc)).toContain(rule);
    });
  }

  test("rejects a missing primitive", () => {
    const errors = errorsOf(mutate("primitive.Room", undefined));
    expect(errors.length).toBeGreaterThan(0);
    expect(
      errors.every((e) => e.kind === "DtcgError" && e.path.startsWith("primitive.Room.")),
    ).toBe(true);
  });

  test("rejects a missing tier", () => {
    expect(rulesOf(mutate("tier.tier3", undefined))).toContain("dtcg:tier.tier3.blur");
  });

  test("rejects unknown tokens so typos cannot silently drop values", () => {
    expect(rulesOf(mutate("focus.scael", { $type: "number", $value: 1.1 }))).toContain(
      "dtcg:focus.scael",
    );
  });

  test("rejects colors whose hex disagrees with components", () => {
    const bad = { $value: { colorSpace: "srgb", components: [1, 1, 1], alpha: 1, hex: "#000000" } };
    expect(rulesOf(mutate("color.dark.text.primary", bad))).toContain(
      "dtcg:color.dark.text.primary",
    );
  });

  test("rejects fractional pixels and wrong units", () => {
    expect(
      rulesOf(
        mutate("focus.outlineWidthPx", { $type: "dimension", $value: { value: 2.5, unit: "px" } }),
      ),
    ).toContain("dtcg:focus.outlineWidthPx");
    expect(
      rulesOf(
        mutate("focus.outlineWidthPx", { $type: "dimension", $value: { value: 3, unit: "rem" } }),
      ),
    ).toContain("dtcg:focus.outlineWidthPx");
  });

  test("rejects invalid JSON and non-object documents with a DtcgError", () => {
    expect(errorsOf("not a document")[0]?.kind).toBe("DtcgError");
    const invalid = parseJson("{ not json");
    expect(invalid.ok ? undefined : invalid.error[0]?.message).toStartWith("invalid JSON:");
  });
});

describe("Easing LUT", () => {
  const lut = Easing.lut(multiplex.motion.eased.easing);

  test("has 256 monotonic uint16 samples from 0 to 65535", () => {
    expect(lut).toHaveLength(LUT_SIZE);
    expect(lut[0]).toBe(0);
    expect(lut[LUT_SIZE - 1]).toBe(LUT_MAX);
    expect(
      lut.every(
        (v, i) =>
          Number.isInteger(v) && v >= 0 && v <= LUT_MAX && (i === 0 || v >= (lut[i - 1] ?? 0)),
      ),
    ).toBe(true);
  });

  test("matches the analytic curve and is ease-out shaped", () => {
    expect(lut[128]).toBe(
      Math.round(Easing.evaluate(multiplex.motion.eased.easing, 128 / 255) * LUT_MAX),
    );
    expect(lut[64] ?? 0).toBeGreaterThan(LUT_MAX * 0.5);
    expect(Easing.evaluate([0, 0, 1, 1], 0.3)).toBeCloseTo(0.3, 9);
  });
});

describe("compile", () => {
  const files = compile(multiplex);
  const byName = new Map(files.map((f) => [f.fileName, f.contents]));
  const get = (name: TargetFileName): string => byName.get(name) ?? "";

  test("emits exactly the five targets, deterministically", () => {
    expect(files.map((f) => f.fileName)).toEqual(TARGETS.map((t) => t.fileName));
    expect(compile(multiplex)).toEqual(files);
    for (const { contents } of files) {
      expect(contents).toContain(
        "GENERATED by @multiplex/tokens from spec/tokens/multiplex.tokens.json. DO NOT EDIT.",
      );
      expect(contents.endsWith("\n")).toBe(true);
      expect(balanced(contents)).toBe(true);
    }
  });

  test("checked-in generated/ matches the spec (run `bun run build` if this fails)", async () => {
    const onDisk = await Promise.all(
      files.map((f) => Bun.file(join(import.meta.dir, "..", "generated", f.fileName)).text()),
    );
    expect(onDisk).toEqual(files.map((f) => f.contents));
  });

  test("multiplex.css exposes custom properties with Tier 1-only light mode", () => {
    const css = get("multiplex.css");
    expect(css).toContain("--mpx-color-canvas: #0a0a0a;");
    expect(css).toContain("--mpx-font-size-caption: max(2.1vh, var(--mpx-min-text));");
    expect(css).toContain("--mpx-ease: cubic-bezier(0.22, 1, 0.36, 1);");
    expect(css).toContain("--mpx-tile-poster-aspect: 2 / 3;");
    expect(css).toContain("@media (prefers-color-scheme: light)");
    expect(css).toContain(
      `:root:is(:not([data-mpx-tier]), [data-mpx-tier="tier1"])[data-mpx-theme="light"] {`,
    );
    for (const tier of TIERS) expect(css).toContain(`:root[data-mpx-tier="${tier}"] {`);
    expect(css).toMatch(/\[data-mpx-tier="tier4"\] \{[^}]*--mpx-safe-inset-x: 24px;/);
    expect(css).not.toMatch(/\[data-mpx-tier="tier[234]"\][^{]*\{[^}]*color-scheme: light/);
  });

  test("MultiplexTokens.swift declares Sendable tokens and the Glass gate", () => {
    const swift = get("MultiplexTokens.swift");
    expect(swift).toContain("public struct MultiplexRGBA: Sendable, Hashable {");
    expect(swift).toContain("public struct MultiplexTierCapabilities: Sendable, Hashable {");
    expect(swift).toContain("canvas: MultiplexRGBA(rgba8: 0x0A0A0AFF)");
    expect(swift).toContain("public enum Glass {");
    expect(swift).toContain("return caps.blur && caps.alphaLayers");
    expect(swift).toContain(
      ".spring(response: springResponse, dampingFraction: springDampingFraction)",
    );
    expect(swift).toMatch(
      /case \.tier4:\s+return MultiplexTierCapabilities\(\s+blur: false,\s+alphaLayers: false/,
    );
  });

  test("MultiplexTokens.kt maps to Compose and Material 3", () => {
    const kt = get("MultiplexTokens.kt");
    expect(kt).toContain("package gg.multiplex.tokens");
    expect(kt).toContain("object MultiplexTokens {");
    expect(kt).toContain("canvas = Color(0xFF0A0A0A),");
    expect(kt).toContain("val Easing = CubicBezierEasing(0.22f, 1.0f, 0.36f, 1.0f)");
    expect(kt).toContain("fun MultiplexPalette.toColorScheme(dark: Boolean): ColorScheme =");
    expect(kt).toContain("spring(dampingRatio = SpringDampingRatio, stiffness = SpringStiffness)");
  });

  test("multiplex_tokens.rs declares TierCapabilities, palettes, and the LUT", () => {
    const rs = get("multiplex_tokens.rs");
    expect(rs).toContain("pub struct TierCapabilities {");
    expect(rs).toContain("pub const TIER4: TierCapabilities = TierCapabilities {");
    expect(rs).toContain("safe_rect: Rect { x: 24, y: 18, w: 592, h: 444 },");
    expect(rs).toContain("canvas: Rgba8::new(0x0A, 0x0A, 0x0A, 0xFF),");
    expect(rs).toContain("pub const EASE_LUT: [u16; 256] = [");
  });

  test("mpx_tokens.h carries packed colors, tier rects, and the exact LUT", () => {
    const h = get("mpx_tokens.h");
    expect(h).toMatch(/^#ifndef MPX_TOKENS_H$/m);
    expect(h).toMatch(/^#endif \/\* MPX_TOKENS_H \*\/$/m);
    expect(h).toMatch(/#define MPX_COLOR_CANVAS_RGBA8\s+UINT32_C\(0x0A0A0AFF\)/);
    expect(h).toMatch(/#define MPX_COLOR_CANVAS_RGB565\s+UINT16_C\(0x0841\)/);
    expect(h).not.toContain("MPX_TIER1_");
    for (const tier of ["TIER2", "TIER3", "TIER4"])
      expect(h).toContain(`#define MPX_${tier}_SAFE_W`);
    expect(h).toMatch(/#define MPX_TIER4_SAFE_W\s+592u/);
    expect(h).toMatch(/#define MPX_TIER4_SAFE_H\s+444u/);
    expect(h).not.toMatch(/\bmalloc\b|\bfloat\b|\bdouble\b/);
    const body = /mpx_ease_lut\[MPX_EASE_LUT_SIZE\] = \{([^}]*)\}/.exec(h)?.[1] ?? "";
    const values = body.match(/\d+(?=u)/g)?.map(Number) ?? [];
    expect(values).toEqual([...Easing.lut(multiplex.motion.eased.easing)]);
  });
});

const run = async (cmd: ReadonlyArray<string>): Promise<{ code: number; out: string }> => {
  const proc = Bun.spawn([...cmd], { stdout: "pipe", stderr: "pipe" });
  const [out, err, code] = await Promise.all([
    new Response(proc.stdout).text(),
    new Response(proc.stderr).text(),
    proc.exited,
  ]);
  return { code, out: out + err };
};

describe("native toolchains (skipped when not installed)", () => {
  const generated = join(import.meta.dir, "..", "generated");

  test.skipIf(Bun.which("rustc") === null)(
    "rustc compiles multiplex_tokens.rs with -D warnings",
    async () => {
      const dir = await mkdtemp(join(tmpdir(), "mpx-tokens-rs-"));
      try {
        const result = await run([
          "rustc",
          "--edition",
          "2021",
          "--crate-type",
          "lib",
          "-D",
          "warnings",
          join(generated, "multiplex_tokens.rs"),
          "-o",
          join(dir, "lib.rlib"),
        ]);
        expect(result.out).toBe("");
        expect(result.code).toBe(0);
      } finally {
        await rm(dir, { recursive: true, force: true });
      }
    },
    30_000,
  );

  test.skipIf(Bun.which("cc") === null)(
    "cc compiles mpx_tokens.h as strict C11 and the LUT sampler agrees",
    async () => {
      const dir = await mkdtemp(join(tmpdir(), "mpx-tokens-c-"));
      try {
        const program = join(dir, "probe.c");
        await Bun.write(
          program,
          [
            "#include <stdio.h>",
            '#include "mpx_tokens.h"',
            "int main(void) {",
            '  printf("%u %u %u %u %u\\n", (unsigned)mpx_ease_sample(0), (unsigned)mpx_ease_sample(65535),',
            "         (unsigned)mpx_ease_sample(32768), (unsigned)mpx_tier4_caps.safe.w, (unsigned)MPX_COLOR_CANVAS_RGB565);",
            "  return 0;",
            "}",
            "",
          ].join("\n"),
        );
        const exe = join(dir, "probe");
        const build = await run([
          "cc",
          "-std=c11",
          "-Wall",
          "-Wextra",
          "-Wpedantic",
          "-Werror",
          "-I",
          generated,
          program,
          "-o",
          exe,
        ]);
        expect(build.out).toBe("");
        expect(build.code).toBe(0);
        const probe = await run([exe]);
        const [start, end, mid, safeW, canvas] = probe.out.trim().split(" ").map(Number);
        expect([start, end, safeW, canvas]).toEqual([0, 65535, 592, 0x0841]);
        const analytic = Easing.evaluate(multiplex.motion.eased.easing, 32768 / 65535) * LUT_MAX;
        expect(Math.abs((mid ?? 0) - analytic)).toBeLessThan(LUT_MAX * 0.002);
      } finally {
        await rm(dir, { recursive: true, force: true });
      }
    },
    30_000,
  );
});
