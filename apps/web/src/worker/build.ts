import { createHash } from "node:crypto";
import { readdir, readFile, writeFile } from "node:fs/promises";
import { resolve } from "node:path";
import type { Site } from "./siteWorker";

/** Scripts, styles and the fonts of every page. The front door's own and rare scripts are not needed. */
const isNeeded = (name: string) =>
  /\.(js|css|woff2)$/.test(name) && !/^(Demo-|inter-(cyrillic|greek|latin-ext)-)/.test(name);

/** What the worker has to know of the build in `dist`. */
async function siteOf(dist: string): Promise<Site> {
  const page = await readFile(resolve(dist, "index.html"), "utf8");
  const entry = /<script type="module"[^>]* src="([^"]+)"/.exec(page)?.[1];
  if (entry === undefined) throw new Error("index.html names no script to start with.");
  const files = (await readdir(resolve(dist, "assets")))
    .filter(isNeeded)
    .toSorted()
    .map((name) => `/assets/${name}`);
  if (!files.includes(entry)) throw new Error(`${entry} is not among the files of the build.`);
  // The names of the files say what is in them.
  const build = createHash("sha256").update(page).update(files.join()).digest("hex").slice(0, 16);
  return { build, entry, files };
}

/** Writes `sw.js` into the build. */
export async function writeSiteWorker(dist: string) {
  const built = await Bun.build({
    entrypoints: [resolve(import.meta.dir, "main.ts")],
    define: { SITE: JSON.stringify(await siteOf(dist)) },
    target: "browser",
    format: "iife",
    minify: true,
  });
  const [script] = built.outputs;
  if (script === undefined) throw new Error("The service worker was not built.");
  await writeFile(resolve(dist, "sw.js"), await script.text());
}
