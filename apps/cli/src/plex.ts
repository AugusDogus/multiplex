import { Effect, Schema as S } from "effect";
import { defineContract, implement } from "@multiplex/capability";
import { account, discover, emulatorOrigin, PlexError, read, report, server } from "./plexClient";

const target = { emulatorOrigin, machineIdentifier: S.optionalKey(S.NonEmptyString) };
const Item = S.Struct({
  ratingKey: S.String,
  title: S.String,
  type: S.String,
  key: S.String,
  duration: S.optionalKey(S.Int),
  viewOffset: S.optionalKey(S.Int),
  viewCount: S.optionalKey(S.Int),
  lastViewedAt: S.optionalKey(S.Int),
});
const ContinueWatching = S.Struct({
  MediaContainer: S.Struct({
    Metadata: S.optionalKey(S.Array(Item)),
    Hub: S.optionalKey(S.Array(S.Struct({ Metadata: S.Array(Item) }))),
  }),
});
const Hub = S.Struct({ title: S.String, type: S.String, size: S.Int, Metadata: S.Array(Item) });
const Rooms = S.Struct({
  rooms: S.Array(S.Struct({ id: S.String, title: S.String, type: S.optionalKey(S.String) })),
});

const servers = defineContract({
  name: "plex.servers",
  description:
    "List verified Plex servers. Supply emulatorOrigin for local fixtures or set MPX_PLEX_TOKEN for live Plex.",
  input: S.Struct({ emulatorOrigin }),
  output: S.Struct({
    servers: S.Array(
      S.Struct({ name: S.String, machineIdentifier: S.String, uri: S.String, owned: S.Boolean }),
    ),
  }),
  error: PlexError,
});
const watching = defineContract({
  name: "plex.continueWatching",
  description: "List in-progress items on a verified server.",
  input: S.Struct(target),
  output: S.Struct({ items: S.Array(Item) }),
  error: PlexError,
});
const search = defineContract({
  name: "plex.search",
  description: "Search library titles grouped by media type.",
  input: S.Struct({ ...target, query: S.String.check(S.isPattern(/\S/)) }),
  output: S.Struct({ hubs: S.Array(Hub) }),
  error: PlexError,
});
const item = { ...target, ratingKey: S.NonEmptyString };
const timeline = defineContract({
  name: "plex.timeline",
  description:
    "Report state, time and duration in milliseconds, or set action to scrobble or unscrobble.",
  input: S.Union([
    S.Struct({
      ...item,
      action: S.optionalKey(S.Literal("timeline")),
      state: S.Literals(["playing", "paused", "stopped"]),
      time: S.Int.check(S.isGreaterThanOrEqualTo(0)),
      duration: S.Int.check(S.isGreaterThan(0)),
    }),
    S.Struct({ ...item, action: S.Literals(["scrobble", "unscrobble"]) }),
  ]),
  output: S.Struct({
    ratingKey: S.String,
    action: S.Literals(["timeline", "scrobble", "unscrobble"]),
  }),
  error: PlexError,
});
const rooms = defineContract({
  name: "rooms.list",
  description: "List active Watch Together rooms.",
  input: S.Struct({ emulatorOrigin }),
  output: Rooms,
  error: PlexError,
});

export const plexCapabilities = [
  implement(servers, (input) =>
    discover(input).pipe(Effect.map((list) => ({ servers: list.map((s) => s.info) }))),
  ),
  implement(
    watching,
    Effect.fn("Plex.continueWatching")(function* (input) {
      const endpoint = yield* server(input);
      const { MediaContainer } = yield* read(endpoint, "/hubs/continueWatching", ContinueWatching);
      return {
        items: MediaContainer.Metadata ?? MediaContainer.Hub?.flatMap((hub) => hub.Metadata) ?? [],
      };
    }),
  ),
  implement(
    search,
    Effect.fn("Plex.search")(function* (input) {
      const endpoint = yield* server(input);
      const query = new URLSearchParams({ query: input.query });
      const { MediaContainer } = yield* read(
        endpoint,
        "/hubs/search?" + query,
        S.Struct({ MediaContainer: S.Struct({ Hub: S.optionalKey(S.Array(Hub)) }) }),
      );
      return { hubs: MediaContainer.Hub ?? [] };
    }),
  ),
  implement(
    timeline,
    Effect.fn("Plex.timeline")(function* (input) {
      const endpoint = yield* server(input);
      const { ratingKey, action = "timeline" } = input;
      const query = new URLSearchParams({ identifier: "com.plexapp.plugins.library" });
      if ("state" in input) {
        query.set("ratingKey", ratingKey);
        query.set("key", "/library/metadata/" + ratingKey);
        query.set("state", input.state);
        query.set("time", String(input.time));
        query.set("duration", String(input.duration));
      } else query.set("key", ratingKey);
      yield* report(endpoint, `/:/${action}?${query}`);
      return { ratingKey, action };
    }),
  ),
  implement(
    rooms,
    Effect.fn("Plex.rooms")(function* (input) {
      const { origin, token } = yield* account(input.emulatorOrigin);
      return yield* read(
        { origin: input.emulatorOrigin ? origin : "https://together.plex.tv", token },
        input.emulatorOrigin ? "/emulate/rooms" : "/rooms",
        Rooms,
      );
    }),
  ),
];
