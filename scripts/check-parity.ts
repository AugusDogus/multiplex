import { existsSync, readdirSync, readFileSync, statSync } from "node:fs";
import { join, relative } from "node:path";

interface ParityContract {
  readonly version: string;
  readonly bannedLiveUiStrings: readonly string[];
  readonly syncplayWire: {
    readonly liveAllowedTopLevelKeys: readonly string[];
    readonly liveBannedTopLevelKeys: readonly string[];
    readonly liveBannedStateFields: readonly string[];
  };
  /** `Set.ready` follows each player's buffer; UI offering a manual ready-up is banned. */
  readonly bannedManualReadyUiStrings: readonly string[];
}

/** Case-insensitive, and a typographic apostrophe counts as a straight one. */
const normalizeCopy = (text: string) => text.toLowerCase().replaceAll("\u2019", "'");

const ROOT = process.cwd();
const CONTRACT_PATH = join(ROOT, "spec/conformance/parity.contract.json");

const SOURCE_ROOTS = [
  "apps/web/src",
  "apps/desktop/src",
  "apps/android/core/src/main",
  "apps/android/app/src/main",
  "apps/apple/Sources",
  "packages/mpx-core/src",
  "apps/consoles",
] as const;

const SOURCE_EXTENSIONS = new Set([".ts", ".tsx", ".rs", ".kt", ".swift", ".c", ".h", ".xml"]);

const SKIP_PATH_SUBSTRINGS = [
  ".test.",
  ".spec.",
  "/tests/",
  "/test/",
  "test_",
  "/host-sim/",
  "/build/",
  "/target/",
  "/.build/",
  "mpx_font_atlas.h",
];

// Explicit allowlist ONLY for offline demo fixture files/strings that cannot render in live mode.
const DEMO_ONLY_ALLOWLIST: ReadonlyMap<string, ReadonlySet<string>> = new Map([
  ["packages/mpx-core/src/mpx_app.c", new Set(["Solaris Drift"])],
]);

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === "object" && value !== null;
}

function isStringArray(value: unknown): value is readonly string[] {
  return Array.isArray(value) && value.every((item) => typeof item === "string");
}

function loadContract(): ParityContract {
  const raw: unknown = JSON.parse(readFileSync(CONTRACT_PATH, "utf8"));
  if (!isRecord(raw) || typeof raw.version !== "string") {
    throw new Error(`Invalid parity contract at ${CONTRACT_PATH}: missing version`);
  }
  if (!isStringArray(raw.bannedLiveUiStrings)) {
    throw new Error(`Invalid parity contract at ${CONTRACT_PATH}: missing bannedLiveUiStrings`);
  }
  if (
    !isRecord(raw.syncplayWire) ||
    !isStringArray(raw.syncplayWire.liveAllowedTopLevelKeys) ||
    !isStringArray(raw.syncplayWire.liveBannedTopLevelKeys) ||
    !isStringArray(raw.syncplayWire.liveBannedStateFields)
  ) {
    throw new Error(`Invalid parity contract at ${CONTRACT_PATH}: missing syncplayWire`);
  }
  if (
    !isRecord(raw.syncplayReady) ||
    !isStringArray(raw.syncplayReady.bannedManualReadyUiStrings)
  ) {
    throw new Error(
      `Invalid parity contract at ${CONTRACT_PATH}: missing syncplayReady.bannedManualReadyUiStrings`,
    );
  }
  return {
    version: raw.version,
    bannedLiveUiStrings: raw.bannedLiveUiStrings,
    syncplayWire: {
      liveAllowedTopLevelKeys: raw.syncplayWire.liveAllowedTopLevelKeys,
      liveBannedTopLevelKeys: raw.syncplayWire.liveBannedTopLevelKeys,
      liveBannedStateFields: raw.syncplayWire.liveBannedStateFields,
    },
    bannedManualReadyUiStrings: raw.syncplayReady.bannedManualReadyUiStrings,
  };
}

function walkFiles(dir: string, out: string[]): void {
  if (!existsSync(dir)) return;
  for (const entry of readdirSync(dir)) {
    const full = join(dir, entry);
    const rel = relative(ROOT, full).replaceAll("\\", "/");
    if (SKIP_PATH_SUBSTRINGS.some((part) => rel.includes(part))) continue;
    const stats = statSync(full);
    if (stats.isDirectory()) {
      walkFiles(full, out);
      continue;
    }
    const dot = entry.lastIndexOf(".");
    if (dot >= 0 && SOURCE_EXTENSIONS.has(entry.slice(dot))) {
      out.push(full);
    }
  }
}

const REQUIRED_PARITY_SUITES = [
  "apps/web/src/app/parity.test.tsx",
  "apps/desktop/tests/parity_state_sweep.rs",
  "apps/android/core/src/test/kotlin/gg/multiplex/core/ParityContractTest.kt",
  "apps/apple/Tests/MultiplexCoreTests/ParityContractTests.swift",
  "packages/mpx-core/tests/test_mpx_core.c",
] as const;

function main(): void {
  const contract = loadContract();
  const files: string[] = [];
  for (const root of SOURCE_ROOTS) {
    walkFiles(join(ROOT, root), files);
  }

  const violations: string[] = [];

  for (const file of files) {
    const rel = relative(ROOT, file).replaceAll("\\", "/");
    const allowed = DEMO_ONLY_ALLOWLIST.get(rel);
    const lines = readFileSync(file, "utf8").split("\n");
    for (let i = 0; i < lines.length; i += 1) {
      const line = lines[i] ?? "";
      for (const banned of contract.bannedLiveUiStrings) {
        if (allowed?.has(banned)) continue;
        if (line.includes(banned)) {
          violations.push(`${rel}:${i + 1}: banned live UI string "${banned}"`);
        }
      }
      const copy = normalizeCopy(line);
      for (const banned of contract.bannedManualReadyUiStrings) {
        if (copy.includes(normalizeCopy(banned))) {
          violations.push(
            `${rel}:${i + 1}: manual ready control "${banned}"; SyncPlay Set.ready must follow the player's buffer and connection, never a button`,
          );
        }
      }
    }
  }

  for (const suite of REQUIRED_PARITY_SUITES) {
    const full = join(ROOT, suite);
    if (!existsSync(full)) {
      violations.push(`Missing required deterministic parity suite: ${suite}`);
      continue;
    }
    const content = readFileSync(full, "utf8");
    if (
      suite !== "packages/mpx-core/tests/test_mpx_core.c" &&
      !content.includes("parity.contract.json")
    ) {
      violations.push(`${suite}: must load spec/conformance/parity.contract.json`);
    }
  }

  if (violations.length > 0) {
    console.error(`Parity contract check failed (${violations.length} violation(s)):`);
    for (const violation of violations) {
      console.error(`  - ${violation}`);
    }
    process.exit(1);
  }

  console.log(
    `Parity contract v${contract.version} passed across ${files.length} source files and ${REQUIRED_PARITY_SUITES.length} deterministic suites.`,
  );
}

main();
