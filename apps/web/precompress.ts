import { readdir, readFile, writeFile } from "node:fs/promises";
import { resolve } from "node:path";
import { promisify } from "node:util";
import { brotliCompress, constants, gzip } from "node:zlib";
import { LinkPreview } from "./linkPreview";
import { writeSiteWorker } from "./src/worker/build";

/**
 * The last step of the build. Writes the pages that `serve.ts` answers shared links with and the
 * service worker, then a `.br` and a `.gz` next to every text file in the build, for `serve.ts` to
 * send as they are. Done once here at the highest setting, so serving costs nothing.
 */
const dist = resolve(import.meta.dir, "dist");

// The same page for every kind of shared link, each with the words for it.
const page = await readFile(resolve(dist, "index.html"), "utf8");
const site = LinkPreview.site(process.env);
await Promise.all(
  LinkPreview.all.map((preview) =>
    writeFile(resolve(dist, LinkPreview.file(preview)), LinkPreview.into(page, preview, site)),
  ),
);

await writeSiteWorker(dist);

const files = await readdir(dist, { recursive: true });
await Promise.all(
  files
    .filter((file) => /\.(?:css|html|js|svg)$/.test(file))
    .map(async (file) => {
      const path = resolve(dist, file);
      const text = await readFile(path);
      const [br, gz] = await Promise.all([
        promisify(brotliCompress)(text, {
          params: { [constants.BROTLI_PARAM_SIZE_HINT]: text.length },
        }),
        promisify(gzip)(text, { level: constants.Z_BEST_COMPRESSION }),
      ]);
      await Promise.all([writeFile(`${path}.br`, br), writeFile(`${path}.gz`, gz)]);
    }),
);
