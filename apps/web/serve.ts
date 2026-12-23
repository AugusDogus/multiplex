import { extname, resolve, sep } from "node:path";
import { Config, Effect } from "effect";

const distDir = resolve(import.meta.dir, "dist");
const indexPath = resolve(distDir, "index.html");

const securityHeaders = {
  "x-content-type-options": "nosniff",
  "referrer-policy": "strict-origin-when-cross-origin",
} as const;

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

const port = await Effect.runPromise(Config.Port("PORT").pipe(Config.withDefault(3000)));
const hostname = await Effect.runPromise(Config.String("HOST").pipe(Config.withDefault("::")));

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
    const target = resolveSafePath(pathname === "/" ? "/index.html" : pathname);
    if (target === null) {
      return new Response("Bad Request", { status: 400, headers: securityHeaders });
    }
    const file = Bun.file(target);
    if (await file.exists()) {
      const cacheControl = pathname.startsWith("/assets/")
        ? "public, max-age=31536000, immutable"
        : "no-cache";
      return new Response(file, {
        headers: { "cache-control": cacheControl, ...securityHeaders },
      });
    }
    // A page here would tell iOS and Android the app-link files exist but are broken.
    if (extname(pathname) !== "" || pathname.startsWith("/.well-known/")) {
      return new Response("Not Found", { status: 404, headers: securityHeaders });
    }
    return new Response(Bun.file(indexPath), {
      headers: { "cache-control": "no-cache", ...securityHeaders },
    });
  },
});

console.log(`Multiplex web listening on ${server.url}`);
