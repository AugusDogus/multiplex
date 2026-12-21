import { afterEach, describe, expect, spyOn, test } from "bun:test";
import { Effect, Result } from "effect";
import { ClientIdentity, Endpoints } from "./config";
import type { VerifiedServer } from "./discovery";
import { DecodeError, PlaylistUnsupported } from "./errors";
import type { MediaItem } from "./library";
import { type Playlist, Playlists } from "./playlists";

const ctx = { endpoints: Endpoints.live(), identity: ClientIdentity.make("playlists-test") };
const server: VerifiedServer = {
  name: "Home",
  machineIdentifier: "abc",
  uri: "https://10-0-0-2.abc.plex.direct:32400",
  accessToken: "server-token",
  local: true,
  relay: false,
};

type Call = { readonly url: URL; readonly init: RequestInit | undefined };
let restore: (() => void) | undefined;
afterEach(() => {
  restore?.();
  restore = undefined;
});
function stub(respond: (url: URL) => Response) {
  const calls: Call[] = [];
  const fake = (input: RequestInfo | URL, init?: RequestInit) => {
    const url = new URL(input instanceof Request ? input.url : String(input));
    calls.push({ url, init });
    return Promise.resolve(respond(url));
  };
  const spy = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(fake, { preconnect: globalThis.fetch.preconnect }),
  );
  restore = () => spy.mockRestore();
  return calls;
}
const run = <A, E>(effect: Effect.Effect<A, E>) => Effect.runPromise(Effect.result(effect));

const item = (type: string, ratingKey = "101"): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type,
  title: `Item ${ratingKey}`,
});
const playlist = (ratingKey: string, extra: Partial<Playlist> = {}): Playlist => ({
  ratingKey,
  key: `/playlists/${ratingKey}/items`,
  title: `List ${ratingKey}`,
  playlistType: "video",
  ...extra,
});
const uri = (ratingKey: string) =>
  `server://abc/com.plexapp.plugins.library/library/metadata/${ratingKey}`;

describe("playlist rules", () => {
  test("items join the playlist type that holds them; channels join none", () => {
    expect(["movie", "episode", "show", "clip"].map((t) => Playlists.typeOf(item(t)))).toEqual([
      "video",
      "video",
      "video",
      "video",
    ]);
    expect(Playlists.typeOf(item("track"))).toBe("audio");
    expect(Playlists.typeOf(item("photo"))).toBe("photo");
    expect(Playlists.typeOf(item("channel"))).toBeUndefined();
  });

  test("only same-type, non-smart playlists accept an item", () => {
    const lists = [
      playlist("1"),
      playlist("2", { smart: true }),
      playlist("3", { playlistType: "audio" }),
      playlist("4", { smart: false }),
    ];
    expect(Playlists.accepting(lists, item("movie")).map((p) => p.ratingKey)).toEqual(["1", "4"]);
    expect(Playlists.accepting(lists, item("track")).map((p) => p.ratingKey)).toEqual(["3"]);
  });

  test("item URIs name the server's library item", () => {
    expect(Playlists.itemUri(server, "101")).toBe(uri("101"));
  });
});

describe("playlist requests", () => {
  test("lists every playlist, or one section's, decoding entries one by one", async () => {
    const calls = stub(() =>
      Response.json({
        MediaContainer: {
          Metadata: [
            playlist("801", { leafCount: 2, smart: false }),
            { ...playlist("802"), leafCount: "3" },
            { ...playlist("803"), playlistType: "smart-ish" },
          ],
        },
      }),
    );
    const all = Result.getOrThrow(await run(Playlists.list(ctx, server)));
    expect(all.map((p) => [p.ratingKey, p.leafCount])).toEqual([
      ["801", 2],
      ["802", 3],
    ]);
    expect(calls[0]?.url.href).toBe(`${server.uri}/playlists`);
    await run(Playlists.list(ctx, server, "4"));
    expect(calls[1]?.url.searchParams.get("sectionID")).toBe("4");
    expect(new Headers(calls[1]?.init?.headers).get("X-Plex-Token")).toBe("server-token");
  });

  test("playlist items come from the playlist", async () => {
    const calls = stub(() => Response.json({ MediaContainer: { Metadata: [item("movie")] } }));
    const items = Result.getOrThrow(await run(Playlists.items(ctx, server, "801")));
    expect(calls[0]?.url.pathname).toBe("/playlists/801/items");
    expect(items.map((i) => i.ratingKey)).toEqual(["101"]);
  });

  test("create POSTs a non-smart playlist of the item's type holding the item", async () => {
    const calls = stub(() => Response.json({ MediaContainer: { Metadata: [playlist("900")] } }));
    const created = Result.getOrThrow(
      await run(Playlists.create(ctx, server, "Weekend & more", item("episode", "202"))),
    );
    expect(created.ratingKey).toBe("900");
    expect(calls[0]?.init?.method).toBe("POST");
    expect(calls[0]?.url.pathname).toBe("/playlists");
    expect(Object.fromEntries(calls[0]?.url.searchParams ?? [])).toEqual({
      type: "video",
      title: "Weekend & more",
      smart: "0",
      uri: uri("202"),
    });
  });

  test("create answered without a playlist is a DecodeError", async () => {
    stub(() => Response.json({ MediaContainer: { Metadata: [] } }));
    const result = await run(Playlists.create(ctx, server, "X", item("movie")));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(DecodeError);
  });

  test("create refuses a channel without asking the server", async () => {
    const calls = stub(() => new Response(""));
    const result = await run(Playlists.create(ctx, server, "TV", item("channel")));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(PlaylistUnsupported);
    expect(Result.isFailure(result) && result.failure.message).toContain("Nothing was created");
    expect(calls).toHaveLength(0);
  });

  test("add PUTs the item URI; delete DELETEs the playlist", async () => {
    const calls = stub(() => new Response(null, { status: 200 }));
    expect(
      Result.isSuccess(await run(Playlists.add(ctx, server, playlist("801"), item("movie")))),
    ).toBe(true);
    expect(Result.isSuccess(await run(Playlists.remove(ctx, server, playlist("801"))))).toBe(true);
    expect(
      calls.map((c) => [c.init?.method, c.url.pathname, c.url.searchParams.get("uri")]),
    ).toEqual([
      ["PUT", "/playlists/801/items", uri("101")],
      ["DELETE", "/playlists/801", null],
    ]);
  });
});
