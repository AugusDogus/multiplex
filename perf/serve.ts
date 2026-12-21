import { port } from "./port";

const dist = new URL("../apps/web/dist/", import.meta.url);
Bun.serve({
  hostname: "127.0.0.1",
  port: port(),
  async fetch(request) {
    const path = new URL(request.url).pathname;
    const file = path === "/" ? "index.html" : path.slice(1);
    if (!/^[\w-][\w./-]*$/.test(file) || file.includes(".."))
      return new Response(null, { status: 404 });
    const asset = Bun.file(new URL(file, dist));
    return (await asset.exists()) ? new Response(asset) : new Response(null, { status: 404 });
  },
});
