/**
 * Who plays what, and who has played what, shaped as Plex Media Server tells them: the sessions of
 * now, the history and the server's own list of accounts. Its owner hears of everybody, and anyone
 * else of their own plays only.
 */
import { Result, Schema as S } from "effect";
import { catalogFor, type EmulateFixture } from "./catalog";
import type { Films } from "./films";
import { unsigned } from "./history";

interface Entry {
  readonly ratingKey: string;
  readonly key: string;
  readonly type: string;
  readonly title: string;
  readonly thumb: string;
  readonly duration?: number;
  readonly parentRatingKey?: string;
  readonly parentTitle?: string;
  readonly parentThumb?: string;
  readonly grandparentRatingKey?: string;
  readonly grandparentTitle?: string;
  readonly grandparentThumb?: string;
  readonly grandparentArt?: string;
  readonly index?: number;
  readonly parentIndex?: number;
}

/** A server knows its owner as 1, and everybody else by their number on plex.tv. */
const ownerId = 1;
const accounts = [
  // A real server lists one without a name.
  { id: 0, name: "" },
  { id: ownerId, name: "viewer" },
  { id: 81, name: "Sam & Jo" },
  { id: 82, name: "Alex" },
  { id: 83, name: "Jordan" },
  { id: 84, name: "Robin" },
];

const sectionOf: Readonly<Record<string, string>> = { movie: "1", episode: "2", track: "4" };

/** Somebody who is made to watch, for as long as the next list leaves them in. */
const Viewer = S.Struct({
  account: S.Int,
  ratingKey: S.String,
  state: S.optionalKey(S.Literals(["playing", "paused", "buffering"])),
  /** Where they are, in milliseconds. It moves on while they play. */
  offset: S.optionalKey(S.Int.check(S.isGreaterThanOrEqualTo(0))),
  device: S.optionalKey(S.String),
  product: S.optionalKey(S.String),
  /** What the server converts for them; nothing when it is absent. */
  converts: S.optionalKey(S.Array(S.Literals(["video", "audio"]))),
  kbps: S.optionalKey(S.Int.check(S.isGreaterThan(0))),
  local: S.optionalKey(S.Boolean),
});
type Viewer = typeof Viewer.Type;
const decodeViewers = S.decodeUnknownResult(S.fromJsonString(S.Array(Viewer)), {
  onExcessProperty: "error",
});

/** The links of a title to what holds it, which the history gives without their numbers. */
const linksOf = (entry: Entry) => ({
  ...(entry.parentRatingKey === undefined
    ? {}
    : { parentKey: `/library/metadata/${entry.parentRatingKey}` }),
  ...(entry.grandparentRatingKey === undefined
    ? {}
    : { grandparentKey: `/library/metadata/${entry.grandparentRatingKey}` }),
  ...(entry.grandparentTitle === undefined ? {} : { grandparentTitle: entry.grandparentTitle }),
  ...(entry.parentThumb === undefined ? {} : { parentThumb: entry.parentThumb }),
  ...(entry.grandparentThumb === undefined ? {} : { grandparentThumb: entry.grandparentThumb }),
  ...(entry.grandparentArt === undefined ? {} : { grandparentArt: entry.grandparentArt }),
  ...(entry.index === undefined ? {} : { index: entry.index }),
  ...(entry.parentIndex === undefined ? {} : { parentIndex: entry.parentIndex }),
});

const played = (entry: Entry) => ({
  key: entry.key,
  ratingKey: entry.ratingKey,
  librarySectionID: sectionOf[entry.type] ?? "1",
  title: entry.title,
  type: entry.type,
  thumb: entry.thumb,
  ...linksOf(entry),
});
/** Of titles that were deleted since, a server still knows the names. */
const deleted = [
  { librarySectionID: "1", title: "Night Ferry", type: "movie" },
  {
    librarySectionID: "2",
    title: "Pilot",
    grandparentTitle: "Lost Signal",
    type: "episode",
    index: 1,
    parentIndex: 1,
  },
];

type Play = (ReturnType<typeof played> | (typeof deleted)[number]) & {
  readonly id: number;
  readonly viewedAt: number;
  readonly accountID: number;
};

const seeded = 160;
/** Made-up plays, often of late and fewer further back: the last is more than a year old. */
function plays(watchable: readonly Entry[], now: number): Play[] {
  const people = [ownerId, 81, ownerId, 82, 83, ownerId, 81];
  return Array.from({ length: seeded }, (_, index) => {
    const entry = watchable[(index * index + index) % watchable.length];
    const gone = deleted[[5, 12].indexOf(index)];
    const what = gone ?? (entry && played(entry));
    return what === undefined
      ? []
      : [
          {
            ...what,
            id: seeded - index,
            viewedAt: now - 60 * (40 + 23 * index * index),
            accountID: people[index % people.length] ?? ownerId,
          },
        ];
  }).flat();
}

type Session = {
  readonly key: string;
  readonly account: number;
  readonly entry: Entry;
  readonly state: string;
  readonly offset: number;
  /** When it was there. */
  readonly at: number;
  readonly player: Readonly<Record<string, string | boolean>>;
  readonly converts: readonly string[];
  readonly kbps: number;
};

const refused = () =>
  Response.json({ error: "Only the owner of this server may ask for that." }, { status: 403 });

export type Activity = ReturnType<typeof serverActivity>;

export function serverActivity(
  fixture: EmulateFixture = "default",
  films?: Films,
  /** Whether the server makes a stream of its own under this name. */
  isConverting: (session: string) => boolean = () => false,
) {
  const entries: readonly Entry[] = [
    ...(films?.entries ?? []),
    ...catalogFor(fixture).filter((entry) => !films || entry.type !== "movie"),
  ];
  const history = plays(
    entries.filter(({ type }) => sectionOf[type] !== undefined),
    Math.floor(Date.now() / 1000),
  );
  const sessions = new Map<string, Session>();
  let pretended: readonly Session[] = [];
  let nextSession = 1;

  const describe = ({ entry, ...session }: Session) => {
    const { key, account, player, state, converts, kbps, at } = session;
    const moved = state === "playing" ? Date.now() - at : 0;
    const name = accounts.find(({ id }) => id === account)?.name ?? `viewer${account}`;
    return {
      ...entry,
      viewOffset: Math.min(session.offset + moved, entry.duration ?? Infinity),
      librarySectionID: sectionOf[entry.type] ?? "1",
      sessionKey: key,
      User: { id: String(account), title: name },
      Player: { ...player, state },
      Session: { id: `session-${key}`, bandwidth: kbps, location: player["local"] ? "lan" : "wan" },
      ...(converts.length === 0
        ? {}
        : {
            TranscodeSession: {
              key: `/transcode/sessions/${key}`,
              throttled: false,
              complete: false,
              speed: 8.4,
              videoDecision: converts.includes("video") ? "transcode" : "copy",
              audioDecision: converts.includes("audio") ? "transcode" : "copy",
            },
          }),
    };
  };

  function pretend(viewers: readonly Viewer[]) {
    const made = viewers.flatMap((viewer): readonly Session[] => {
      const entry = entries.find(({ ratingKey }) => ratingKey === viewer.ratingKey);
      if (entry === undefined) return [];
      // The same person on the same title goes on as they were.
      const before = pretended.find(
        (session) => session.account === viewer.account && session.entry === entry,
      );
      return [
        {
          key: before?.key ?? String(nextSession++),
          account: viewer.account,
          entry,
          state: viewer.state ?? "playing",
          offset: viewer.offset ?? 0,
          at: Date.now(),
          player: {
            title: viewer.device ?? "Living Room",
            product: viewer.product ?? "Plex for Apple TV",
            local: viewer.local ?? true,
          },
          converts: viewer.converts ?? [],
          kbps: viewer.kbps ?? 8000,
        },
      ];
    });
    if (made.length !== viewers.length) return false;
    pretended = made;
    return true;
  }

  /** The plays that `q` asks for, as far as the asking account may see them. */
  function listed(req: Request, q: URLSearchParams, only: number | undefined) {
    const param = (name: string) => q.get(name) ?? req.headers.get(name);
    const names = ["accountID", "librarySectionID", "metadataItemID", "viewedAt>", "viewedAt<"];
    const asked = names.map((name) => [name, unsigned(q.get(name))] as const);
    const start = unsigned(param("X-Plex-Container-Start") ?? "0");
    const size = unsigned(param("X-Plex-Container-Size") ?? String(history.length));
    if (
      start === undefined ||
      size === undefined ||
      asked.some(([name, value]) => q.has(name) && value === undefined)
    )
      return Response.json(
        { error: "Filters, container start and size must be nonnegative integers." },
        { status: 400 },
      );
    const wanted = new Map(asked);
    const holds = (name: string, test: (value: number) => boolean) => {
      const value = wanted.get(name);
      return value === undefined || test(value);
    };
    const rows = history
      .filter(
        (play) =>
          (only === undefined || play.accountID === only) &&
          holds("accountID", (id) => play.accountID === id) &&
          holds("librarySectionID", (id) => play.librarySectionID === String(id)) &&
          holds("viewedAt>", (at) => play.viewedAt >= at) &&
          holds("viewedAt<", (at) => play.viewedAt <= at) &&
          holds(
            "metadataItemID",
            (id) =>
              "ratingKey" in play &&
              [play.key, play.parentKey, play.grandparentKey].includes(`/library/metadata/${id}`),
          ),
      )
      // Oldest first, unless it is asked for the other way round.
      .toSorted((a, b) => a.viewedAt - b.viewedAt || a.id - b.id);
    if (q.get("sort") === "viewedAt:desc") rows.reverse();
    const Metadata = rows
      .slice(start, start + size)
      .map(({ id, ...play }) => ({ historyKey: `/status/sessions/history/${id}`, ...play }));
    return Response.json({
      MediaContainer: {
        size: Metadata.length,
        totalSize: rows.length,
        offset: start,
        ...(Metadata.length === 0 ? {} : { Metadata }),
      },
    });
  }

  const find = (ratingKey: string | null) => entries.find((entry) => entry.ratingKey === ratingKey);

  return {
    /** A player has told where it is. */
    reported: (req: Request, { searchParams: q }: URL, account: number) => {
      const entry = find(q.get("ratingKey"));
      const device =
        req.headers.get("X-Plex-Client-Identifier") ?? q.get("X-Plex-Client-Identifier");
      const state = q.get("state");
      if (entry === undefined || state === null) return;
      const place = `${account} ${device}`;
      if (state === "stopped") return void sessions.delete(place);
      const stream = req.headers.get("X-Plex-Session-Identifier") ?? q.get("session") ?? "";
      const said = (name: string) => req.headers.get(name) ?? q.get(name);
      const before = sessions.get(place);
      sessions.set(place, {
        key: before?.entry === entry ? before.key : String(nextSession++),
        account,
        entry,
        state,
        offset: unsigned(q.get("time")) ?? 0,
        at: Date.now(),
        player: {
          title: said("X-Plex-Device-Name") ?? said("X-Plex-Platform") ?? "",
          product: said("X-Plex-Product") ?? "",
          local: true,
        },
        converts: isConverting(stream) ? ["video", "audio"] : [],
        kbps: 8000,
      });
    },

    /** Somebody has seen a title to its end. */
    watched: (ratingKey: string, account: number) => {
      const entry = find(ratingKey);
      if (entry === undefined || sectionOf[entry.type] === undefined) return;
      const viewedAt = Math.floor(Date.now() / 1000);
      history.push({ ...played(entry), id: history.length + 1, viewedAt, accountID: account });
    },

    /** Puts these viewers in place of those of the last time. What they watch has to exist. */
    pretend: (body: string) => {
      const viewers = decodeViewers(body);
      return Result.isSuccess(viewers) && pretend(viewers.success)
        ? Response.json({ watching: pretended.length })
        : Response.json({ error: "Invalid viewers" }, { status: 400 });
    },

    route: (req: Request, url: URL, account: number): Response | undefined => {
      if (req.method !== "GET" && req.method !== "HEAD") return undefined;
      const isOwner = account === ownerId;
      if (url.pathname === "/status/sessions/history/all")
        return listed(req, url.searchParams, isOwner ? undefined : account);
      if (url.pathname === "/status/sessions") {
        if (!isOwner) return refused();
        const Metadata = [...pretended, ...sessions.values()].map(describe);
        return Response.json({
          MediaContainer: {
            size: Metadata.length,
            ...(Metadata.length === 0 ? {} : { Metadata }),
          },
        });
      }
      if (url.pathname === "/accounts") {
        if (!isOwner) return refused();
        return Response.json({
          MediaContainer: {
            size: accounts.length,
            identifier: "com.plexapp.system.accounts",
            Account: accounts.map(({ id, name }) => ({
              id,
              key: `/accounts/${id}`,
              name,
              thumb: "",
            })),
          },
        });
      }
      return undefined;
    },
  };
}
