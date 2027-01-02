import { afterEach, describe, expect, spyOn, test } from "bun:test";
import { Effect, Result, Schema as S } from "effect";
import { renderToStaticMarkup } from "react-dom/server";
import type { Session } from "../client/auth";
import { ClientIdentity, Endpoints } from "../client/config";
import type { VerifiedServer } from "../client/discovery";
import { createWebClient } from "../client/index";
import type { Library, LibrarySection, MediaKind } from "../client/library";
import { type PinnedSource, SidebarPins } from "../client/pinnedSources";
import { SidebarProvider } from "../components/ui/sidebar";
import { AppSidebar } from "../components/v1/AppSidebar";
import { AllLibraries } from "../components/v1/LibraryPickerDrawer";
import { SidebarAll } from "../components/v1/SidebarAll";
import type { Catalog } from "./Home";
import { runResult } from "./run";
import { LibraryTabs } from "./LibraryView";
import {
  partialCatalog,
  type SectionsState,
  type ServerGroup,
  ServerGroups,
  ServerLibraries,
} from "./serverLibraries";

const noop = () => {};

const server = (name: string, id: string): VerifiedServer => ({
  name,
  machineIdentifier: id,
  uri: `https://${id}.plex.direct:32400`,
  accessToken: `${id}-token`,
  local: false,
  relay: false,
});
const haus = server("Haus", "haus");
const cabin = server("Cabin", "cabin");
const attic = server("Attic", "attic");
const servers = [haus, cabin, attic];

const session: Session = {
  user: { id: 1, uuid: "u1", username: "augie", title: "augie" },
  token: "haus-token",
};

const section = (key: string, kind: MediaKind, type: string, title: string): LibrarySection => ({
  kind,
  section: { key, type, title },
});
const loaded = (entry: LibrarySection): Library => ({
  ...entry,
  items: [{ ratingKey: "m1", key: "/library/metadata/m1", type: "movie", title: "Movie" }],
});

// Both servers use section key 1, as real servers do.
const films = loaded(section("1", "movies", "movie", "Films"));
const anime = section("1", "tv", "show", "Anime");
const jazz = section("2", "music", "artist", "Jazz");

const catalog = (extra: Partial<Catalog> = {}): Catalog => ({
  server: haus,
  libraries: [films],
  channels: [],
  continueWatching: [],
  hubs: [],
  pinned: [],
  ...extra,
});

const cabinLoaded: SectionsState = { kind: "Loaded", sections: [anime, jazz] };
const atticFailed: SectionsState = { kind: "Failed", message: "Attic timed out.", retrying: false };

const groupsOf = (
  data: Catalog,
  sections: readonly (readonly [string, SectionsState])[] = [
    ["cabin", cabinLoaded],
    ["attic", atticFailed],
  ],
) =>
  ServerGroups.of({
    session,
    servers,
    catalogOf: (id) => (id === data.server.machineIdentifier ? data : undefined),
    here: data.server.machineIdentifier,
    pinned: data.pinned,
    sections: new Map(sections),
  });

const actions = {
  current: { kind: "Section", sectionKey: "1" },
  pinning: null,
  onOpenServerSection: noop,
  onOpenLiveTv: noop,
  onTogglePin: noop,
  onRetryServer: noop,
} as const;

const renderAll = (groups: readonly ServerGroup[], pinning: PinnedSource | null = null) =>
  renderToStaticMarkup(
    <SidebarProvider>
      <SidebarAll groups={groups} {...actions} pinning={pinning} />
    </SidebarProvider>,
  );

const renderMain = (data: Catalog) => {
  const groups = groupsOf(data);
  return renderToStaticMarkup(
    <SidebarProvider>
      <AppSidebar
        onOpenWatchlist={() => {}}
        session={session}
        server={data.server}
        servers={servers}
        homeUsers={[]}
        onSwitchProfile={() => Promise.resolve(undefined)}
        onSwitchServer={noop}
        groups={groups}
        pins={ServerGroups.pins(groups, data.pinned)}
        {...actions}
        onNavigate={noop}
        onSettings={noop}
        onSignOut={noop}
      />
    </SidebarProvider>,
  );
};

/** The row for one library on one server. */
function rowOf(groups: readonly ServerGroup[], id: string, title: string) {
  const content = groups.find((g) => g.server.machineIdentifier === id)?.content;
  const row =
    content?.kind === "Loaded" ? content.rows.find((entry) => entry.title === title) : undefined;
  if (row === undefined) throw new Error(`No ${title} row on ${id}`);
  return row;
}

let restore = () => {};
afterEach(() => {
  restore();
  restore = () => {};
});

type Seen = { readonly url: URL; readonly token: string | null; readonly init?: RequestInit };

function stubFetch(answer: (url: URL, init?: RequestInit) => Response | Error) {
  const seen: Seen[] = [];
  const fake = (input: RequestInfo | URL, init?: RequestInit) => {
    const url = new URL(input instanceof Request ? input.url : String(input));
    seen.push({
      url,
      token: new Headers(init?.headers).get("X-Plex-Token"),
      ...(init === undefined ? {} : { init }),
    });
    const response = answer(url, init);
    return response instanceof Error ? Promise.reject(response) : Promise.resolve(response);
  };
  const spy = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(fake, { preconnect: globalThis.fetch.preconnect }),
  );
  restore = () => spy.mockRestore();
  return seen;
}

const client = createWebClient({
  endpoints: Endpoints.live(),
  identity: ClientIdentity.make("server-libraries-test"),
});

/** Resolves once `store` satisfies `done`. */
const settled = (store: ServerLibraries, done: () => boolean) =>
  new Promise<void>((resolve) => {
    if (done()) return resolve();
    const stop = store.subscribe(() => {
      if (!done()) return;
      stop();
      resolve();
    });
  });

describe("ServerLibraries", () => {
  test("lists every server with its own token; one failing leaves the rest, and Retry recovers it", async () => {
    let atticOnline = false;
    const seen = stubFetch((url) => {
      if (url.hostname.startsWith("attic") && !atticOnline) return new TypeError("refused");
      return Response.json({
        MediaContainer: {
          Directory: [
            { key: "1", type: "show", title: "Anime" },
            { key: "9", type: "unknown", title: "Skipped" },
          ],
        },
      });
    });
    const store = ServerLibraries.create((entry) => runResult(client.sections(entry)));
    const kind = (id: string) => store.snapshot().get(id)?.kind;

    store.track(servers);
    expect(servers.map((s) => kind(s.machineIdentifier))).toEqual([
      "Loading",
      "Loading",
      "Loading",
    ]);
    await settled(store, () => servers.every((s) => kind(s.machineIdentifier) !== "Loading"));
    expect(store.snapshot().get("cabin")).toEqual({ kind: "Loaded", sections: [anime] });
    expect(kind("haus")).toBe("Loaded");
    expect(store.snapshot().get("attic")).toMatchObject({ kind: "Failed", retrying: false });

    // One light request each, and no server ever sees another's token.
    expect(seen.map((s) => s.url.pathname)).toEqual(Array(3).fill("/library/sections"));
    for (const { url, token } of seen) expect(token).toBe(`${url.hostname.split(".")[0]}-token`);

    // The same servers from a refreshed discovery are not asked again.
    store.track(structuredClone(servers));
    expect(seen).toHaveLength(3);

    atticOnline = true;
    store.retry("attic");
    store.retry("attic");
    expect(store.snapshot().get("attic")).toMatchObject({ kind: "Failed", retrying: true });
    await settled(store, () => kind("attic") === "Loaded");
    expect(seen).toHaveLength(4);
    expect(seen[3]?.token).toBe("attic-token");
  });

  test("the tabs of its libraries join when a server has said them, and are not waited for", async () => {
    const tabs = Promise.withResolvers<{ readonly 1: readonly ["library"] }>();
    const store = ServerLibraries.create(
      () => Promise.resolve(Result.succeed([anime])),
      () => tabs.promise,
    );
    store.track([cabin]);
    await settled(store, () => store.snapshot().get("cabin")?.kind === "Loaded");
    const listed = { kind: "Loaded", sections: [anime] } as const;
    expect(store.snapshot().get("cabin")).toEqual(listed);
    tabs.resolve({ 1: ["library"] });
    await settled(store, () => store.snapshot().get("cabin") !== undefined);
    await Promise.resolve();
    expect(store.snapshot().get("cabin")).toEqual({ ...listed, pivots: { 1: ["library"] } });
    // A page opened with that shows the library, though nobody knows what is in it.
    const partial = {
      ...partialCatalog(cabin, { ...listed, pivots: { 1: ["library"] } }),
      pinned: [],
    };
    expect(LibraryTabs.has(partial, "1")).toBe(true);
    expect(LibraryTabs.has({ ...partial, partial: undefined }, "1")).toBe(false);
  });

  test("an answer from a server's previous connection is dropped", async () => {
    const answers = new Map<string, (sections: readonly LibrarySection[]) => void>();
    const store = ServerLibraries.create(
      ({ uri }) =>
        new Promise((resolve) => {
          answers.set(uri, (sections) => resolve(Result.succeed(sections)));
        }),
    );
    const moved = { ...cabin, uri: "https://cabin-remote.plex.direct:32400" };
    store.track([cabin]);
    store.track([moved]);
    answers.get(moved.uri)?.([jazz]);
    await settled(store, () => store.snapshot().get("cabin")?.kind === "Loaded");
    answers.get(cabin.uri)?.([anime]);
    await Promise.resolve();
    expect(store.snapshot().get("cabin")).toEqual({ kind: "Loaded", sections: [jazz] });
  });
});

describe("More", () => {
  test("shows every server's libraries inline, each with its own options menu", () => {
    const html = renderAll(
      groupsOf(
        catalog({ channels: [{ id: "ch1", title: "MPX", epgIdentifier: "epg", vcn: "2" }] }),
      ),
    );
    for (const name of ["Haus", "Cabin", "Attic", "Films", "Anime", "Jazz", "Live TV"])
      expect(html).toContain(`>${name}</span>`);
    expect(html).not.toContain("Other Servers");
    for (const title of ["Films", "Anime", "Jazz"])
      expect(html).toContain(`aria-label="${title} options"`);
    // Only the browsed server's section 1 is current, and every row's address names its server.
    expect(html.match(/data-active="true"/g)).toHaveLength(1);
    expect(
      [...html.matchAll(/href="\/library\?section=(\d+)&amp;server=(\w+)"/g)].map((m) => [
        m[1],
        m[2],
      ]),
    ).toEqual([
      ["1", "haus"],
      ["1", "cabin"],
      ["2", "cabin"],
    ]);
  });

  test("a server still loading spins, and a failed one offers Retry", () => {
    const html = renderAll(groupsOf(catalog(), [["attic", atticFailed]]));
    expect(html).toContain('aria-label="Loading Cabin libraries"');
    expect(html).toContain("animate-spin");
    expect(html).toContain("Server offline");
    expect(html).toContain('aria-label="Retry connection to Attic"');
    expect(html).not.toMatch(/\.\.\.|…/);

    const retrying = renderAll(
      groupsOf(catalog(), [["attic", { ...atticFailed, retrying: true }]]),
    );
    expect(retrying).toMatch(/<button[^>]*disabled=""[^>]*aria-label="Reconnecting to Attic"/);
  });

  test("the mobile drawer lists the same servers with pin buttons", () => {
    const pinned = [SidebarPins.forSection(cabin, jazz.section, false)];
    const html = renderToStaticMarkup(
      <AllLibraries groups={groupsOf(catalog({ pinned }))} {...actions} />,
    );
    for (const name of ["Haus", "Cabin", "Attic"]) expect(html).toContain(`>${name}</h3>`);
    expect(html).toContain('aria-label="Pin Films"');
    expect(html).toContain('aria-label="Pin Anime"');
    expect(html).toContain('aria-label="Unpin Jazz"');
    expect(html).toContain('aria-label="Retry connection to Attic"');
  });
});

describe("pins across servers", () => {
  const Envelope = S.fromJsonString(
    S.Struct({ value: S.fromJsonString(S.Array(S.Struct({ id: S.String, value: S.String }))) }),
  );

  test("pinning a library on another server saves that server's pin and shows it at once", async () => {
    let stored = "{}";
    const seen = stubFetch((_url, init) => {
      if (init?.method !== "POST")
        return Response.json({ settings: [{ id: "experience", type: "json", value: stored }] });
      stored = S.decodeUnknownSync(Envelope)(init.body).value[0]?.value ?? stored;
      return Response.json({});
    });
    const row = rowOf(groupsOf(catalog()), "cabin", "Anime");
    expect(row.pinned).toBe(false);
    const pinned = await Effect.runPromise(client.togglePinnedSource(session, row.source, "pin"));
    expect(pinned).toEqual([
      {
        key: "source--tv--cabin--com.plexapp.plugins.library--1",
        sourceType: "tv",
        machineIdentifier: "cabin",
        providerIdentifier: "com.plexapp.plugins.library",
        directoryID: "1",
        title: "Anime",
        serverFriendlyName: "Cabin",
        isFullOwnedServer: false,
      },
    ]);
    // Pins belong to the account: only plex.tv is told, with the account's token.
    expect(new Set(seen.map((s) => `${s.url.host} ${s.token}`))).toEqual(
      new Set(["clients.plex.tv haus-token"]),
    );

    const after = catalog({ pinned });
    expect(renderMain(after)).toContain(">Anime</span>");
    expect(renderMain(catalog())).not.toContain(">Anime</span>");
    // Section 1 on the browsed server is a different library and stays unpinned.
    expect(rowOf(groupsOf(after), "cabin", "Anime").pinned).toBe(true);
    expect(rowOf(groupsOf(after), "haus", "Films").pinned).toBe(false);

    const unpinned = await Effect.runPromise(
      client.togglePinnedSource(session, row.source, "unpin"),
    );
    expect(unpinned).toEqual([]);
  });

  test("two pinned libraries of one name say which server each is on, and others do not", () => {
    const pinned = [
      SidebarPins.forSection(haus, films.section, true),
      SidebarPins.forSection(attic, section("9", "movies", "movie", "Films").section, false),
      SidebarPins.forSection(cabin, anime.section, false),
    ];
    const words = renderMain(catalog({ pinned })).replace(/<[^>]*>/g, "|");
    expect(words).toMatch(/Films\|+ Haus\|/);
    expect(words).toMatch(/Films\|+ Attic\|/);
    expect(words).not.toMatch(/Anime\|+ Cabin/);
    const alone = renderMain(catalog({ pinned: pinned.slice(0, 1) })).replace(/<[^>]*>/g, "|");
    expect(alone).not.toMatch(/Films\|+ Haus/);
  });

  test("the sidebar keeps pins of servers that have not answered, and drops deleted libraries", () => {
    const pinned = [
      SidebarPins.forSection(attic, section("7", "music", "artist", "Records").section, false),
      SidebarPins.forSection(cabin, section("8", "movies", "movie", "Deleted").section, false),
      SidebarPins.forSection(haus, films.section, true),
      SidebarPins.forSection(server("Gone", "gone"), anime.section, false),
    ];
    const pins = ServerGroups.pins(groupsOf(catalog()), pinned);
    expect(pins.map((p) => [p.title, p.kind, p.serverName, p.active])).toEqual([
      ["Records", "music", "Attic", false],
      ["Films", "movies", "Haus", true],
    ]);
  });

  test("a pin being saved spins only on its own server's row", () => {
    const groups = groupsOf(catalog());
    const html = renderAll(groups, rowOf(groups, "cabin", "Anime").source);
    expect(html).toMatch(/aria-label="Anime options"[^>]*><svg[^>]*animate-spin/);
    expect(html).not.toMatch(/aria-label="Films options"[^>]*><svg[^>]*animate-spin/);
  });
});
