/** Deterministic multi-target compiler: one validated `Marquee` model in, five source files out. */
import type { Marquee } from "./schema.ts";
import { emitC } from "./targets/c.ts";
import { emitCss } from "./targets/css.ts";
import { emitKotlin } from "./targets/kotlin.ts";
import { emitRust } from "./targets/rust.ts";
import { emitSwift } from "./targets/swift.ts";

export const TARGETS = [
  { fileName: "marquee.css", emit: emitCss },
  { fileName: "MarqueeTokens.swift", emit: emitSwift },
  { fileName: "MarqueeTokens.kt", emit: emitKotlin },
  { fileName: "marquee_tokens.rs", emit: emitRust },
  { fileName: "mpx_tokens.h", emit: emitC },
] as const;

export type TargetFileName = (typeof TARGETS)[number]["fileName"];

export type GeneratedFile = { readonly fileName: TargetFileName; readonly contents: string };

/** Pure: identical input always yields byte-identical output (no clocks, no host state). */
export const compile = (model: Marquee): ReadonlyArray<GeneratedFile> =>
  TARGETS.map(({ fileName, emit }) => ({ fileName, contents: emit(model) }));
