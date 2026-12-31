import { readFileSync } from "node:fs";
import { join } from "node:path";

/** Rules in `spec/conformance/README.md` and the cases that prove them must match by name. */

const SPEC = join(process.cwd(), "spec/conformance");
const FILES = [
  "syncplay.vectors.json",
  "room.vectors.json",
  "succession.vectors.json",
  "standstill.vectors.json",
] as const;

const readme = readFileSync(join(SPEC, "README.md"), "utf8");
const problems: string[] = [];

const rulesSection = /^## Rules\n([\s\S]*?)^## /m.exec(readme)?.[1] ?? "";
const rules = new Set(Array.from(rulesSection.matchAll(/^- `([a-z-]+)`:/gm), ([, name]) => name));
if (rules.size === 0) problems.push('README.md: no rules found under "## Rules"');

const isRecord = (value: unknown): value is Record<string, unknown> =>
  typeof value === "object" && value !== null;

const proven = new Set<unknown>();
for (const file of FILES) {
  const spec: unknown = JSON.parse(readFileSync(join(SPEC, file), "utf8"));
  const groups = Object.entries(isRecord(spec) ? spec : {}).filter(([key]) =>
    key.endsWith("Vectors"),
  );
  const cases: unknown[] = groups.flatMap(([, group]) => group);
  if (cases.length === 0) problems.push(`${file}: no cases found`);
  for (const entry of cases) {
    const { id, rule } = isRecord(entry) ? entry : {};
    if (typeof rule === "string" && rules.has(rule)) proven.add(rule);
    else problems.push(`${file}: ${id} has the rule "${rule}", which README.md does not list`);
  }
}
for (const rule of rules) if (!proven.has(rule)) problems.push(`README.md: "${rule}" has no case`);

/** The README's table: core, code, then the test that runs each of FILES. */
const cores = Array.from(readme.matchAll(/^\| \w+ +\|(.*)\|$/gm), ([, cells = ""]) =>
  cells.split("|").map((cell) => cell.trim().replaceAll("`", "")),
).filter(([code]) => code !== "Code");
if (cores.length !== 5) problems.push(`README.md: ${cores.length} cores in the table, expected 5`);

/** How a test names the file: by its name, or by what the build passes it. */
const NAMES = {
  "syncplay.vectors.json": ["syncplay.vectors.json", '"multiplex.vectors"'],
  "room.vectors.json": ["room.vectors.json", '"multiplex.roomVectors"'],
  "succession.vectors.json": ["succession.vectors.json", '"multiplex.successionVectors"'],
  "standstill.vectors.json": ["standstill.vectors.json", '"multiplex.standstillVectors"'],
} as const;
for (const [, ...tests] of cores)
  for (const [index, file] of FILES.entries()) {
    const test = tests[index] ?? "";
    if (test === "not yet") continue;
    const source = readFileSync(join(process.cwd(), test), "utf8");
    if (!NAMES[file].some((name) => source.includes(name)))
      problems.push(`${test}: does not read ${file}`);
  }

if (problems.length > 0) {
  console.error(`Conformance check failed (${problems.length}):`);
  for (const problem of problems) console.error(`  - ${problem}`);
  process.exit(1);
}
console.log(`Conformance: ${rules.size} rules, each with a case.`);
