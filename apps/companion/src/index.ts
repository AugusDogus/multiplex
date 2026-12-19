import { createHash, timingSafeEqual } from "node:crypto";
import { createRegistry, defineContract, implement, toHttpHandler } from "@multiplex/capability";
import { Config, Effect, Option, Redacted, Schema as S } from "effect";
import { RoomId } from "./fields";
import { guestCapabilities } from "./guest";
import { consoleCapability, consoleProfile } from "./lan";
import { makePreviews, renderCard, renderRoom } from "./preview";
import { makeWellKnown } from "./well-known";

const health = defineContract({
  name: "companion.health",
  description: "Check companion availability.",
  input: S.Record(S.String, S.Never),
  output: S.Struct({ ok: S.Literal(true) }),
  error: S.Never,
});
const aliases = new Map([
  ["/api/rooms/preview", "companion.registerPreview"],
  ["/api/guest/tickets", "companion.issueGuestTicket"],
  ["/api/guest/verify", "companion.verifyGuestTicket"],
  ["/api/lan/stream-plan", "companion.planConsoleStream"],
]);
export const operatorPaths = new Set([
  "/capabilities/companion.issueGuestTicket",
  "/capabilities/companion.registerPreview",
]);
const Origin = S.String.check(
  S.makeFilter((value: string) => {
    const url = URL.parse(value);
    return (
      ((url?.protocol === "http:" || url?.protocol === "https:") &&
        (value === url.origin || value === url.origin + "/")) ||
      "Expected a bare HTTP(S) origin"
    );
  }),
);
const digest = (value: string) => createHash("sha256").update(value).digest();
export const operatorKey = Config.option(Config.Redacted("COMPANION_OPERATOR_KEY"));

export const makeCompanion = Effect.gen(function* () {
  const origin = yield* Config.schema(Origin, "COMPANION_PUBLIC_ORIGIN").pipe(
    Config.withDefault("https://multiplex.gg"),
  );
  const webOrigin = yield* Config.schema(Origin, "COMPANION_WEB_ORIGIN").pipe(
    Config.withDefault("https://app.multiplex.gg"),
  );
  const key = Option.getOrUndefined(yield* operatorKey);
  const auth =
    key && Redacted.value(key).length >= 32 ? digest("Bearer " + Redacted.value(key)) : undefined;
  const allowlist = yield* Config.String("COMPANION_LAN_ALLOWLIST").pipe(Config.withDefault(""));
  const { capability, unfurl } = yield* makePreviews(
    new URL(origin).origin,
    new URL(webOrigin).origin,
  );
  const wellKnown = yield* makeWellKnown;
  const registry = createRegistry([
    implement(health, () => Effect.succeed({ ok: true as const })),
    capability,
    ...(yield* guestCapabilities),
    consoleCapability(allowlist),
  ]);
  const http = toHttpHandler(registry);

  async function fetch(request: Request) {
    const url = new URL(request.url);
    const path = url.pathname;
    if (request.method === "GET") {
      if (path === "/health") return Response.json({ ok: true });
      if (path === "/api/lan/profile") return consoleProfile(url.searchParams.get("console"));
      if (path === "/multiplex.css")
        return new Response(
          Bun.file(new URL("../../../packages/tokens/generated/multiplex.css", import.meta.url)),
        );
      if (path === "/room.css")
        return new Response(Bun.file(new URL("./room.css", import.meta.url)));
      if (path === "/watch-together.png")
        return new Response(Bun.file(new URL("./watch-together.png", import.meta.url)));
      const known = wellKnown(path);
      if (known) return known;
      if (path.startsWith("/watch/")) {
        const roomId = path.slice(7);
        if (!S.is(RoomId)(roomId))
          return Response.json({ message: "Supply a valid roomId." }, { status: 400 });
        return new Response(null, { status: 308, headers: { location: "/r/" + roomId } });
      }
      if (path.startsWith("/og/") && path.endsWith(".svg")) {
        const roomId = path.slice(4, -4);
        if (!S.is(RoomId)(roomId))
          return Response.json({ message: "Supply a valid roomId." }, { status: 400 });
        return renderCard(await Effect.runPromise(unfurl(roomId)));
      }
      if (path.startsWith("/r/") || path === "/api/unfurl") {
        const roomId = path.startsWith("/r/") ? path.slice(3) : url.searchParams.get("roomId");
        if (!S.is(RoomId)(roomId))
          return Response.json({ message: "Supply a valid roomId." }, { status: 400 });
        const card = await Effect.runPromise(unfurl(roomId));
        return path === "/api/unfurl" && !request.headers.get("accept")?.includes("text/html")
          ? Response.json(card, { headers: { "cache-control": "no-store" } })
          : renderRoom(card);
      }
    }
    const name = aliases.get(path);
    if (name) url.pathname = "/capabilities/" + name;
    if (request.method === "POST" && operatorPaths.has(url.pathname)) {
      if (!auth || !timingSafeEqual(auth, digest(request.headers.get("authorization") ?? "")))
        return Response.json(
          { message: "A configured companion operator key is required." },
          { status: 401 },
        );
    }
    const result = await http(name ? new Request(url, request) : request);
    // Schema diagnostics can quote untrusted input, including accidentally supplied credentials.
    if (result.status === 400)
      return Response.json(
        { message: "Invalid request body. Check the operation schema in /openapi.json." },
        { status: 400 },
      );
    result.headers.set("cache-control", "no-store");
    return result;
  }
  return { registry, fetch };
});
