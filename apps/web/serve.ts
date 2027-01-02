import { extname, resolve, sep } from "node:path";
import { Config, Effect } from "effect";
import { LinkPreview } from "./linkPreview";
import { securityHeaders as headersFor } from "./securityHeaders";
import { retiredWorker } from "./src/worker/retired";
import { SitePage } from "./src/site/sitePage";

const distDir = resolve(import.meta.dir, "dist");
const indexPath = resolve(distDir, "index.html");

const securityHeaders = headersFor(await Bun.file(indexPath).text());

const decodePathname = (pathname: string): string | null =>
  Effect.runSync(
    Effect.try(() => decodeURIComponent(pathname)).pipe(Effect.orElseSucceed(() => null)),
  );

const resolveSafePath = (pathname: string): string | null => {
  const decoded = decodePathname(pathname);
  if (decoded === null || decoded.includes("\0")) return null;
  const candidate = resolve(distDir, "." + decoded);
  if (candidate !== distDir && !candidate.startsWith(distDir + sep)) return null;
  return candidate;
};

/** What `precompress.ts` wrote, smallest first. Browsers offer Brotli over HTTPS only. */
const encodings = [
  { name: "br", extension: ".br" },
  { name: "gzip", extension: ".gz" },
] as const;

const accepts = (header: string, encoding: string) =>
  header.split(",").some((offer) => {
    const [name, ...params] = offer.split(";").map((part) => part.trim());
    return name === encoding && !params.some((param) => /^q=0(?:\.0*)?$/.test(param));
  });

/** A file from the build, in the smallest form the browser takes. */
async function send(request: Request, path: string, cacheControl: string, status = 200) {
  const file = Bun.file(path);
  const headers = {
    "cache-control": cacheControl,
    "content-type": file.type,
    vary: "accept-encoding",
    ...securityHeaders,
  };
  const offered = request.headers.get("accept-encoding") ?? "";
  for (const { name, extension } of encodings) {
    if (!accepts(offered, name)) continue;
    const compressed = Bun.file(path + extension);
    if (await compressed.exists())
      return new Response(compressed, {
        status,
        headers: { ...headers, "content-encoding": name },
      });
  }
  return new Response(file, { status, headers });
}

const port = await Effect.runPromise(Config.Port("PORT").pipe(Config.withDefault(3000)));
const hostname = await Effect.runPromise(Config.String("HOST").pipe(Config.withDefault("::")));

/** `SITE_WORKER=off` takes the service worker back from every browser that has it. No build is needed. */
const isWorkerOff =
  (await Effect.runPromise(Config.String("SITE_WORKER").pipe(Config.withDefault("on")))) === "off";

const server = Bun.serve({
  development: false,
  hostname,
  port,
  async fetch(request) {
    if (request.method !== "GET" && request.method !== "HEAD") {
      return new Response("Method Not Allowed", {
        status: 405,
        headers: { allow: "GET, HEAD", ...securityHeaders },
      });
    }
    const { pathname } = new URL(request.url);
    if (isWorkerOff && pathname === "/sw.js")
      return new Response(retiredWorker, {
        headers: {
          "cache-control": "no-cache",
          "content-type": "text/javascript;charset=utf-8",
          ...securityHeaders,
        },
      });
    const target = resolveSafePath(pathname);
    if (target === null) {
      return new Response("Bad Request", { status: 400, headers: securityHeaders });
    }
    if (target !== distDir && (await Bun.file(target).exists())) {
      const cacheControl = pathname.startsWith("/assets/")
        ? "public, max-age=31536000, immutable"
        : "no-cache";
      return send(request, target, cacheControl);
    }
    // A page here would tell iOS and Android the app-link files exist but are broken.
    if (extname(pathname) !== "" || pathname.startsWith("/.well-known/")) {
      return new Response("Not Found", { status: 404, headers: securityHeaders });
    }
    // The same page says that nothing is here; the status tells everyone else.
    const status = SitePage.of(request.url) === "NotFound" ? 404 : 200;
    const page = resolve(distDir, LinkPreview.file(LinkPreview.of(request.url)));
    return send(request, page, "no-cache", status);
  },
});

console.log(`Multiplex web listening on ${server.url}`);
