/**
 * `bun run build`: validate spec/tokens/multiplex.tokens.json and write generated/.
 * `bun run build --check`: fail if generated/ is stale instead of writing.
 */
import { join } from "node:path";
import { compile } from "./compile.ts";
import { formatSchemaError, parseJson } from "./schema.ts";
import { SOURCE_PATH } from "./targets/shared.ts";

const packageDir = join(import.meta.dir, "..");
const specPath = join(packageDir, "..", "..", SOURCE_PATH);
const outDir = join(packageDir, "generated");
const checkOnly = process.argv.includes("--check");

const specFile = Bun.file(specPath);
if (!(await specFile.exists())) {
  console.error(
    `multiplex: token spec not found at ${specPath}. Nothing was generated; restore ${SOURCE_PATH}.`,
  );
  process.exit(1);
}

const parsed = parseJson(await specFile.text());
if (!parsed.ok) {
  console.error(
    `multiplex: ${SOURCE_PATH} failed validation (${parsed.error.length} error(s)). generated/ was left untouched.`,
  );
  for (const error of parsed.error) console.error(`  ${formatSchemaError(error)}`);
  process.exit(1);
}

const files = compile(parsed.value);
const readCurrent = async (path: string): Promise<string | undefined> => {
  const file = Bun.file(path);
  return (await file.exists()) ? file.text() : undefined;
};
const changed = (
  await Promise.all(
    files.map(async (file) => ({
      ...file,
      path: join(outDir, file.fileName),
      current: await readCurrent(join(outDir, file.fileName)),
    })),
  )
).filter((file) => file.current !== file.contents);
const stale = changed.map((file) => file.fileName);
if (!checkOnly) await Promise.all(changed.map((file) => Bun.write(file.path, file.contents)));

if (checkOnly && stale.length > 0) {
  console.error(
    `multiplex: generated/ is stale: ${stale.join(", ")}. Run \`bun --filter @multiplex/tokens build\` and commit the result.`,
  );
  process.exit(1);
}
console.log(
  `multiplex: ${checkOnly ? "verified" : "compiled"} ${files.length} targets in packages/tokens/generated (${files.map((f) => f.fileName).join(", ")})`,
);
