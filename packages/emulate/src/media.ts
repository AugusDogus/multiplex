import type { Activity } from "./activity";
import { artworkPng, logoPng } from "./artwork";
import {
  artworkOf,
  bookChapters,
  catalogFor,
  channel,
  type EmulateFixture,
  item,
  chaptersOf,
  markers,
  partKey,
  sections,
  songLength,
  thumb,
  transcode,
} from "./catalog";
import { browseMeta, browseValues, credit, describe, peopleFound, rowFilter } from "./details";
import type { Films } from "./films";
import { playbackHistory, unsigned } from "./history";
import { retime, tunerStream } from "./transport";

export const machineIdentifier = "multiplex-local-pms";
const epg = "tv.plex.providers.epg.xmltv:73";
function metadata(Metadata: readonly unknown[]) {
  return Response.json({ MediaContainer: { size: Metadata.length, Metadata } });
}
function guide(path: string, url: URL) {
  // Older fixtures use provider 71. Both identifiers require a literal colon.
  const route = /^\/tv\.plex\.providers\.epg\.xmltv:(?:71|73)(\/.*)$/.exec(path)?.[1];
  if (path === "/livetv/dvrs") {
    const tuner = {
      parentID: 1,
      key: "1",
      uuid: "tuner",
      uri: url.origin,
      protocol: "http",
      status: "available",
      state: "idle",
      lastSeenAt: 1700000000,
      canTranscode: "1",
      deviceId: "mpx",
      make: "Multiplex",
      model: "Local",
      modelNumber: "1",
      source: "antenna",
      sources: "antenna",
      thumb,
      title: channel.title,
      tuners: "1",
      ChannelMapping: [
        { channelKey: channel.id, deviceIdentifier: "mpx", enabled: "1", lineupIdentifier: "dvr" },
      ],
      Setting: [],
    };
    const dvr = {
      key: "1",
      uuid: "dvr",
      language: "en",
      lineupTitle: "Local",
      lineup: "dvr",
      country: "US",
      refreshedAt: 1700000000,
      epgIdentifier: epg,
      Device: [tuner],
      Lineup: [{ id: "dvr", title: "Local" }],
      Setting: [],
    };
    return Response.json({ MediaContainer: { size: 1, Dvr: [dvr] } });
  }
  // A real server's lineup names the grid key `key` and has no `id` or `gridKey`.
  if (path === "/livetv/epg/channels") {
    const { title, vcn: channelVcn, callSign, gridKey: key } = channel;
    return Response.json({
      MediaContainer: { size: 1, Channel: [{ key, title, channelVcn, callSign, thumb }] },
    });
  }
  if (route === "/lineups/dvr/channels" || path === "/livetv/channels")
    return Response.json({ MediaContainer: { size: 1, Channel: [channel] } });
  const beginsAt = Math.floor(Date.now() / 1800000) * 1800;
  const endsAt = beginsAt + 1800;
  // As on a real server, the grid answers one channel by its key or programs by their type. What is
  // on air here is an episode (4), so asking for movies alone (1) lists nothing. A `date` is a day
  // in UTC, whatever the clock on the viewer's wall says.
  if (route === "/grid") {
    const date = url.searchParams.get("date");
    const days = [beginsAt, endsAt - 1].map((at) => new Date(at * 1000).toISOString().slice(0, 10));
    if (date !== null && !days.includes(date)) return metadata([]);
    const type = url.searchParams.get("type");
    const key = url.searchParams.get("channelGridKey");
    const listed =
      (key === null || key === channel.gridKey) &&
      (type === null ? key !== null : type.split(",").includes("4"));
    if (!listed) return metadata([]);
  }
  if (route === "/grid" || route === "/hubs/onnow/all" || path === "/livetv/epg") {
    return metadata([
      {
        ...item("301", "clip", "On Air"),
        onAir: true,
        Media: [
          {
            id: 301,
            channelID: 301,
            channelIdentifier: channel.id,
            channelCallSign: channel.callSign,
            channelTitle: channel.title,
            channelVcn: channel.vcn,
            channelThumb: thumb,
            protocol: "hls",
            videoResolution: "90",
            audioChannels: 1,
            beginsAt,
            endsAt,
            onAir: true,
            Part: [{ key: "/livetv/301/live.m3u8" }],
          },
        ],
      },
    ]);
  }
}
/**
 * A real server answers 200 whether or not it tuned. Success names the live session, which only
 * the transcoder can stream; the part's own playlist is a 404. A refusal says why in `message`.
 *
 * The session has its own rating key and a five-minute window from now, which is not the program's:
 * only the guide says when that ends. The same device tuning again gets the same session, and it
 * holds its tuner until a timeline report says `stopped`.
 */
type Tuner = { readonly device: string; readonly session: string; readonly ratingKey: string };
function tune(
  tuners: Map<string, Tuner>,
  device: string,
  dvr: string | undefined,
  key: string | undefined,
) {
  if (dvr !== "1" || key !== channel.gridKey)
    return Response.json({
      MediaContainer: { size: 0, message: "Could not tune channel. Please check your tuner." },
    });
  const held = [...tuners.values()].find((tuner) => tuner.device === device);
  const session = held?.session ?? `/livetv/sessions/${crypto.randomUUID()}`;
  const ratingKey = held?.ratingKey ?? String(9000 + tuners.size);
  tuners.set(session, { device, session, ratingKey });
  const now = Math.floor(Date.now() / 1000);
  return Response.json({
    MediaContainer: {
      size: 1,
      MediaSubscription: [
        {
          key: "1",
          type: "4",
          title: "This Episode",
          MediaGrabOperation: [
            {
              status: "inprogress",
              Metadata: {
                ratingKey,
                key: session,
                type: "episode",
                title: "On Air",
                duration: 1800000,
                Media: [
                  {
                    id: 301,
                    channelIdentifier: channel.id,
                    beginsAt: now,
                    endsAt: now + 300,
                    Part: [
                      {
                        id: 301,
                        key: `${session}/index.m3u8`,
                        Stream: [
                          { id: 1, streamType: 1, codec: "h264" },
                          { id: 2, streamType: 2, codec: "aac", channels: 2, languageCode: "eng" },
                        ],
                      },
                    ],
                  },
                ],
              },
            },
          ],
        },
      ],
    },
  });
}

/** The library an item is in, which its own metadata names. */
function sectionOf(ratingKey: string) {
  const section = sections.find(({ key = "-" }) => ratingKey.startsWith(key));
  return section
    ? { librarySectionID: Number(section.key), librarySectionTitle: section.title }
    : {};
}

const hubTitles = new Map([
  ["movie", "Movies"],
  ["show", "TV Shows"],
  ["episode", "Episodes"],
  ["channel", "Live TV"],
  ["artist", "Artists"],
  ["album", "Albums"],
  ["track", "Tracks"],
  ["photo", "Photos"],
  ["photoalbum", "Photo Albums"],
]);

function page(
  req: Request,
  q: URLSearchParams,
  entries: Array<
    ReturnType<typeof item> & {
      lastViewedAt: number;
      viewCount: number;
      year?: number;
      rating?: number;
      duration?: number;
      originallyAvailableAt?: string;
    }
  >,
  extra: object = {},
) {
  const param = (name: string) => q.get(name) ?? req.headers.get(name);
  const offset = unsigned(param("X-Plex-Container-Start") ?? "0");
  const limit = unsigned(param("X-Plex-Container-Size") ?? String(entries.length));
  if (offset === undefined || limit === undefined)
    return Response.json(
      { error: "Container start and size must be nonnegative integers." },
      { status: 400 },
    );
  const sort = param("sort");
  if (sort) {
    const [field, direction = "asc"] = sort.split(":");
    const sign = direction === "desc" ? -1 : 1;
    entries.sort((a, b) => {
      switch (field) {
        case "title":
        case "titleSort":
          return sign * a.title.localeCompare(b.title);
        case "originallyAvailableAt":
          return sign * (a[field] ?? "").localeCompare(b[field] ?? "");
        case "year":
        case "rating":
        case "duration":
        case "addedAt":
        case "lastViewedAt":
        case "viewCount":
          return sign * ((a[field] ?? 0) - (b[field] ?? 0));
        case "ratingKey":
          return sign * (Number(a.ratingKey) - Number(b.ratingKey));
        default:
          return 0;
      }
    });
  }
  const Metadata = entries.slice(offset, offset + limit);
  return Response.json({
    MediaContainer: {
      totalSize: entries.length,
      offset,
      size: Metadata.length,
      ...extra,
      Metadata,
    },
  });
}

const pivots = (type: string | undefined) =>
  type === "photo"
    ? ["recommended", "library", "playlists"]
    : ["recommended", "library", "collections", "playlists", "categories"];
/** What the server has to browse, and by which tabs. Photos have no collections or genres here. */
function providers() {
  const Directory = sections.map(({ key, type, title }) => ({
    id: key,
    key: `/library/sections/${key}`,
    type,
    title,
    Pivot: pivots(type).map((id) => ({ id, key: `/library/sections/${key}/${id}`, title: id })),
  }));
  return {
    MediaContainer: {
      size: 1,
      MediaProvider: [
        {
          identifier: "com.plexapp.plugins.library",
          title: "Library",
          Feature: [
            {
              key: "/library/sections",
              type: "content",
              Directory: [{ title: "Home" }, ...Directory],
            },
            { key: "/hubs/search", type: "search" },
          ],
        },
      ],
    },
  };
}

export function library(
  fixture: EmulateFixture = "default",
  films?: Films,
  /** Hears who plays what. */
  activity?: Activity,
  /** What the server itself calls the account with this number. */
  accountOf: (userId: number) => number = (userId) => userId,
) {
  const tuners = new Map<string, Tuner>();
  const history = playbackHistory(fixture, films);
  const items: (ReturnType<typeof catalogFor> | Films["entries"])[number][] = [
    ...(films ? structuredClone(films.entries) : []),
    ...structuredClone(catalogFor(fixture)).filter((i) => !films || i.type !== "movie"),
  ];
  const parts = items.flatMap((entry) =>
    "Media" in entry ? entry.Media.flatMap((media) => media.Part) : [],
  );
  const collections = [
    {
      ratingKey: "901",
      key: "/library/collections/901/children",
      type: "collection",
      subtype: "movie",
      title: "Sci-Fi Classics",
      sectionId: "1",
      summary: "Ships, signals and the people who answer them.",
      thumb: artworkOf("collections", "901"),
      art: artworkOf("collections", "901"),
      childCount: 2,
      itemKeys: ["101", "102"],
    },
    ...(fixture === "stress"
      ? [
          {
            ratingKey: "902",
            key: "/library/collections/902/children",
            type: "collection",
            subtype: "movie",
            title: "Late Night Cyberpunk & Long-Form Sci-Fi Marathon Collection",
            sectionId: "1",
            summary: "Long nights and longer flights.",
            thumb: artworkOf("collections", "902"),
            art: artworkOf("collections", "902"),
            childCount: 4,
            itemKeys: ["103", "104", "105", "106"],
          },
        ]
      : []),
  ];
  const collectionEntry = ({
    itemKeys: _keys,
    sectionId: _sec,
    ...entry
  }: (typeof collections)[0]) => entry;
  interface StoredPlaylist {
    ratingKey: string;
    title: string;
    playlistType: "video" | "audio" | "photo";
    smart: boolean;
    /** What it holds, in order. Each has a number of its own there, apart from the title's. */
    entries: { id: number; key: string }[];
  }
  let nextPlaylistId = 803;
  let nextEntryId = 7001;
  const entriesOf = (keys: readonly string[]) => keys.map((key) => ({ id: nextEntryId++, key }));
  const userPlaylists = new Map<number, StoredPlaylist[]>();
  function playlistsFor(userId: number): StoredPlaylist[] {
    let list = userPlaylists.get(userId);
    if (!list) {
      list = [
        {
          ratingKey: "801",
          title: "Friday Night",
          playlistType: "video",
          smart: false,
          entries: entriesOf(["101", "102"]),
        },
        ...(fixture === "stress"
          ? [
              {
                ratingKey: "802",
                title: "Weekend Binge Watch Queue With A Deliberately Long Playlist Name",
                playlistType: "video" as const,
                smart: false,
                entries: entriesOf(["103", "104", "108"]),
              },
            ]
          : []),
      ];
      userPlaylists.set(userId, list);
    }
    return list;
  }

  function parseUriRatingKeys(uri: string | null): string[] {
    if (!uri) return [];
    const match = /\/library\/metadata\/([0-9,]+)/.exec(uri);
    if (!match?.[1]) return [];
    return match[1].split(",").filter((key) => items.some((entry) => entry.ratingKey === key));
  }

  function serializePlaylist(pl: StoredPlaylist) {
    const entries = pl.entries.flatMap(({ key }) => items.filter((i) => i.ratingKey === key));
    const duration = entries.reduce((sum, e) => sum + ("duration" in e ? e.duration : 0), 0);
    return {
      ratingKey: pl.ratingKey,
      key: `/playlists/${pl.ratingKey}/items`,
      guid: `com.plexapp.agents.none://${pl.ratingKey}`,
      type: "playlist",
      title: pl.title,
      playlistType: pl.playlistType,
      smart: pl.smart,
      leafCount: entries.length,
      duration,
      composite: artworkOf("metadata", pl.ratingKey),
      thumb: artworkOf("metadata", pl.ratingKey),
      addedAt: 1700000000,
    };
  }

  /** Puts an entry behind the one numbered `after`, or first without one. */
  function moveEntry(pl: StoredPlaylist, id: number, after: string | null) {
    const entry = pl.entries.find((e) => e.id === id);
    const rest = pl.entries.filter((e) => e !== entry);
    const place = after === null ? 0 : rest.findIndex((e) => e.id === Number(after)) + 1;
    if (!entry || (after !== null && place === 0))
      return Response.json({ error: "Unknown playlist item." }, { status: 404 });
    if (pl.smart)
      return Response.json({ error: "A smart playlist orders itself." }, { status: 400 });
    pl.entries = rest.toSpliced(place, 0, entry);
    return metadata([serializePlaylist(pl)]);
  }

  function selectStreams(partId: number, q: URLSearchParams) {
    const part = parts.find((p) => p.id === partId);
    if (!part) return Response.json({ error: "Unknown library part." }, { status: 404 });
    const audio = unsigned(q.get("audioStreamID"));
    const subtitle = unsigned(q.get("subtitleStreamID"));
    const tracks = part.Stream ?? [];
    if (
      (q.has("audioStreamID") && !tracks.some((s) => s.streamType === 2 && s.id === audio)) ||
      (q.has("subtitleStreamID") &&
        subtitle !== 0 &&
        !tracks.some((s) => s.streamType === 3 && s.id === subtitle))
    )
      return Response.json(
        {
          error: "Choose audio and subtitle stream IDs from this part or use 0 for subtitles off.",
        },
        { status: 400 },
      );
    for (const stream of tracks) {
      if (stream.streamType === 2 && audio !== undefined) stream.selected = stream.id === audio;
      if (stream.streamType === 3 && subtitle !== undefined)
        stream.selected = stream.id === subtitle;
    }
    return new Response(null, { status: 200 });
  }

  return (req: Request, url: URL, userId: number) => {
    const playlists = playlistsFor(userId);
    const { pathname: path, searchParams: q } = url;
    if (req.method === "PUT") {
      if (path === "/actions/removeFromContinueWatching") {
        const key = q.get("ratingKey");
        if (!key) return Response.json({ error: "Supply a ratingKey to remove." }, { status: 400 });
        return history.removeFromContinueWatching(key);
      }
      const partId = unsigned(/^\/library\/parts\/(\d+)$/.exec(path)?.[1] ?? null);
      if (partId !== undefined) return selectStreams(partId, q);
      const [, plMove, moved] = /^\/playlists\/(\d+)\/items\/(\d+)\/move$/.exec(path) ?? [];
      const plRename = /^\/playlists\/(\d+)$/.exec(path)?.[1];
      if (plMove || plRename) {
        const pl = playlists.find((entry) => entry.ratingKey === (plMove ?? plRename));
        if (!pl) return Response.json({ error: "Unknown playlist." }, { status: 404 });
        if (plMove) return moveEntry(pl, Number(moved), q.get("after"));
        const title = q.get("title")?.trim();
        if (!title) return Response.json({ error: "Supply a playlist title." }, { status: 400 });
        pl.title = title;
        return new Response(null, { status: 200 });
      }
      const plAdd = /^\/playlists\/(\d+)\/items$/.exec(path)?.[1];
      if (plAdd) {
        const pl = playlists.find((entry) => entry.ratingKey === plAdd);
        if (!pl) return Response.json({ error: "Unknown playlist." }, { status: 404 });
        const keys = parseUriRatingKeys(q.get("uri"));
        if (keys.length === 0)
          return Response.json({ error: "Supply a valid library metadata uri." }, { status: 400 });
        pl.entries.push(...entriesOf(keys.filter((k) => !pl.entries.some(({ key }) => key === k))));
        return metadata([serializePlaylist(pl)]);
      }
    }
    if (req.method === "POST" && path === "/playlists") {
      const title = q.get("title")?.trim();
      const rawType = q.get("type") ?? "video";
      if (!title || (rawType !== "video" && rawType !== "audio" && rawType !== "photo"))
        return Response.json(
          { error: "Supply a playlist title and video, audio, or photo type." },
          { status: 400 },
        );
      const created: StoredPlaylist = {
        ratingKey: String(nextPlaylistId++),
        title,
        playlistType: rawType,
        smart: q.get("smart") === "1",
        entries: entriesOf(parseUriRatingKeys(q.get("uri"))),
      };
      playlists.push(created);
      return metadata([serializePlaylist(created)]);
    }
    if (req.method === "DELETE") {
      const [, plFrom, taken] = /^\/playlists\/(\d+)\/items\/(\d+)$/.exec(path) ?? [];
      if (plFrom) {
        const pl = playlists.find((entry) => entry.ratingKey === plFrom);
        const place = pl?.entries.findIndex((entry) => entry.id === Number(taken)) ?? -1;
        if (!pl || place < 0)
          return Response.json({ error: "Unknown playlist item." }, { status: 404 });
        if (pl.smart)
          return Response.json({ error: "A smart playlist fills itself." }, { status: 400 });
        pl.entries.splice(place, 1);
        return metadata([serializePlaylist(pl)]);
      }
      const plDel = /^\/playlists\/(\d+)$/.exec(path)?.[1];
      if (plDel) {
        const idx = playlists.findIndex((entry) => entry.ratingKey === plDel);
        if (idx < 0) return Response.json({ error: "Unknown playlist." }, { status: 404 });
        playlists.splice(idx, 1);
        return new Response(null, { status: 200 });
      }
    }
    const tuned = /^\/livetv\/dvrs\/([^/]+)\/channels\/([^/]+)\/tune$/.exec(path);
    if (req.method === "POST" && tuned) {
      const device = req.headers.get("X-Plex-Client-Identifier");
      if (!device)
        return Response.json({ error: "Supply X-Plex-Client-Identifier." }, { status: 400 });
      return tune(tuners, device, tuned[1], tuned[2]);
    }
    const live = url.searchParams.get("key");
    if (path === "/:/timeline" && live?.startsWith("/livetv/sessions/")) {
      if (url.searchParams.get("state") === "stopped") tuners.delete(live);
      return new Response(null, { status: 200 });
    }
    if (path === "/livetv/sessions")
      return metadata(
        [...tuners.values()].map(({ session, ratingKey }) => ({
          ...item(ratingKey, "episode", "On Air"),
          key: session,
        })),
      );
    if (req.method === "GET" || req.method === "POST") {
      const account = accountOf(userId);
      const result = history.update(req, url, (key) => activity?.watched(key, account));
      if (result?.ok && path === "/:/timeline") activity?.reported(req, url, account);
      if (result) return result;
    }
    if (req.method !== "GET" && req.method !== "HEAD") return;
    if (path === "/library/sections")
      return Response.json({ MediaContainer: { size: sections.length, Directory: sections } });
    if (path === "/media/providers") return Response.json(providers());
    const match = /^\/library\/metadata\/(\d+)(\/children)?$/.exec(path);
    const includeMarkers = q.get("includeMarkers") === "1" || (match && !match[2]);
    /** Shows and seasons carry how many episodes they hold and how many were watched. */
    const leaves = (entry: (typeof items)[number]) => {
      if (entry.type !== "show" && entry.type !== "season") return {};
      const episodes = items.filter(
        (i) =>
          i.type === "episode" &&
          (i.parentRatingKey === entry.ratingKey ||
            ("grandparentRatingKey" in i && i.grandparentRatingKey === entry.ratingKey)),
      );
      return {
        leafCount: episodes.length,
        viewedLeafCount: episodes.filter((i) => (history.get(i.ratingKey)?.viewCount ?? 0) > 0)
          .length,
      };
    };
    const decorate = (entry: (typeof items)[number]) => ({
      // What is made up for every other title would be untrue about a real film.
      ...(films?.has(entry.ratingKey) ? {} : describe(entry)),
      ...entry,
      ...leaves(entry),
      ...history.get(entry.ratingKey),
      ...(includeMarkers &&
      !films?.has(entry.ratingKey) &&
      (entry.type === "movie" || entry.type === "episode")
        ? { Marker: markers }
        : {}),
      ...(q.get("includeChapters") === "1" && entry.type === "movie" && !films?.has(entry.ratingKey)
        ? { Chapter: chaptersOf(entry.ratingKey) }
        : {}),
      ...(q.get("includeChapters") === "1" && entry.type === "track" && "parentTitle" in entry
        ? { Chapter: bookChapters("duration" in entry ? entry.duration : 0) }
        : {}),
    });
    // Songs are played too, but this row is for what was not watched to its end.
    const continued = () =>
      history
        .recent()
        .flatMap((key) => items.filter((i) => i.ratingKey === key && i.type !== "track"));
    // The hub's own `key`, which a client pages it from.
    if (path === "/hubs/continueWatching/items") return page(req, q, continued().map(decorate));
    if (path === "/hubs/continueWatching") {
      // Titles are numbered after the library they are in.
      const only = q.get("contentDirectoryID")?.split(",");
      const inOnly = (key: string) => only === undefined || only.some((id) => key.startsWith(id));
      return metadata(
        continued()
          .filter((i) => inOnly(i.ratingKey))
          .map(decorate),
      );
    }
    if (path === "/hubs") {
      const count = unsigned(q.get("count") ?? "12") ?? 12;
      const Hub = [
        { type: "movie", section: "1", id: "home.movies.recent", title: "Recently Added Movies" },
        { type: "show", section: "2", id: "home.television.recent", title: "Recently Added TV" },
      ].map(({ type, section, id, title }) => {
        const all = items.filter((i) => i.type === type).toSorted((a, b) => b.addedAt - a.addedAt);
        const Metadata = all.slice(0, count).map(decorate);
        const key = `/library/sections/${section}/all?type=${type === "movie" ? 1 : 2}&sort=addedAt:desc`;
        return {
          hubIdentifier: id,
          key,
          hubKey: key,
          type,
          title,
          size: Metadata.length,
          more: all.length > count,
          Metadata,
        };
      });
      return Response.json({ MediaContainer: { size: Hub.length, Hub } });
    }
    const values =
      /^\/library\/sections\/(\d+)\/(genre|year|decade|contentRating|director|categories)$/.exec(
        path,
      );
    if (values?.[1] && values[2]) {
      const sec = sections.find((s) => s.key === values[1]);
      if (!sec) return Response.json({ error: "Unknown library section." }, { status: 404 });
      const Directory = browseValues(
        values[1],
        values[2],
        items.filter((i) => i.type === sec.type),
      );
      return Response.json({ MediaContainer: { size: Directory?.length ?? 0, Directory } });
    }
    const inProgress = /^\/hubs\/sections\/(\d+)\/continueWatching\/items$/.exec(path)?.[1];
    if (inProgress)
      return page(
        req,
        q,
        history
          .recent()
          .filter((k) => k.startsWith(inProgress))
          .flatMap((k) => items.filter((i) => i.ratingKey === k).map(decorate)),
      );
    /** How many titles start with each letter, in title order: the jump strip. */
    const letters = /^\/library\/sections\/(\d+)\/firstCharacter$/.exec(path)?.[1];
    if (letters) {
      const sec = sections.find((s) => s.key === letters);
      if (!sec) return Response.json({ error: "Unknown library section." }, { status: 404 });
      const counts = new Map<string, number>();
      for (const { title, type } of items) {
        if (type !== sec.type) continue;
        const letter = /^[a-z]/i.test(title) ? title.slice(0, 1).toUpperCase() : "#";
        counts.set(letter, (counts.get(letter) ?? 0) + 1);
      }
      const Directory = Array.from(counts)
        .toSorted(([a], [b]) => a.localeCompare(b))
        .map(([title, size]) => ({ size, key: encodeURIComponent(title), title }));
      return Response.json({ MediaContainer: { size: Directory.length, Directory } });
    }
    const related = /^\/library\/metadata\/(\d+)\/related$/.exec(path)?.[1];
    if (related) {
      const from = items.find((i) => i.ratingKey === related);
      const Metadata = items
        .filter((i) => i.type === from?.type && i.ratingKey !== related)
        .map(decorate);
      const Hub =
        Metadata.length > 0
          ? [
              {
                hubIdentifier: `${from?.type}.similar`,
                key: `/library/metadata/${related}/similar`,
                type: from?.type,
                title: "Related",
                size: Metadata.length,
                Metadata,
              },
            ]
          : [];
      return Response.json({ MediaContainer: { size: Hub.length, Hub } });
    }
    const leavesOf = /^\/library\/metadata\/(\d+)\/allLeaves$/.exec(path)?.[1];
    if (leavesOf)
      return page(
        req,
        q,
        items
          .filter(
            (i) =>
              (i.type === "episode" || i.type === "track") &&
              (i.parentRatingKey === leavesOf ||
                ("grandparentRatingKey" in i && i.grandparentRatingKey === leavesOf)),
          )
          .map(decorate)
          .filter(rowFilter(q)),
      );
    const sectionHub = /^\/hubs\/sections\/(\d+)$/.exec(path)?.[1];
    if (sectionHub) {
      const sec = sections.find((s) => s.key === sectionHub);
      if (!sec) return Response.json({ error: "Unknown library section." }, { status: 404 });
      const count = unsigned(q.get("count") ?? "12") ?? 12;
      const secItems = items.filter((i) => i.ratingKey.startsWith(sectionHub)).map(decorate);
      const begun = history
        .recent()
        .filter((k) => k.startsWith(sectionHub))
        .flatMap((k) => secItems.filter((i) => i.ratingKey === k));
      const cwItems = begun.slice(0, count);
      const recentItems = secItems.toSorted((a, b) => b.addedAt - a.addedAt).slice(0, count);
      const Hub = [
        ...(cwItems.length > 0
          ? [
              {
                hubIdentifier: `${sec.type}.inprogress.${sectionHub}`,
                key: `/hubs/sections/${sectionHub}/continueWatching/items`,
                type: sec.type,
                title: "Continue Watching",
                size: cwItems.length,
                more: begun.length > count,
                Metadata: cwItems,
              },
            ]
          : []),
        ...(recentItems.length > 0
          ? [
              {
                hubIdentifier: `${sec.type}.recentlyadded.${sectionHub}`,
                key: `/library/sections/${sectionHub}/all?sort=addedAt:desc`,
                type: sec.type,
                title: `Recently Added in ${sec.title}`,
                size: recentItems.length,
                more: secItems.length > count,
                Metadata: recentItems,
              },
            ]
          : []),
      ];
      return Response.json({ MediaContainer: { size: Hub.length, Hub } });
    }
    const colSection = /^\/library\/sections\/(\d+)\/collections$/.exec(path)?.[1];
    if (colSection && sections.some((s) => s.key === colSection)) {
      const entries = collections.filter((c) => c.sectionId === colSection).map(collectionEntry);
      return Response.json({
        MediaContainer: {
          totalSize: entries.length,
          offset: 0,
          size: entries.length,
          Metadata: entries,
        },
      });
    }
    const colChildren = /^\/library\/collections\/(\d+)\/children$/.exec(path)?.[1];
    if (colChildren) {
      const col = collections.find((c) => c.ratingKey === colChildren);
      if (!col) return Response.json({ error: "Unknown collection." }, { status: 404 });
      return page(
        req,
        q,
        col.itemKeys.flatMap((key) =>
          items
            .filter((i) => i.ratingKey === key)
            .map((i) => ({ ...decorate(i), ...sectionOf(key) })),
        ),
      );
    }
    if (path === "/playlists") {
      const secId = q.get("sectionID");
      const sec = secId ? sections.find((s) => s.key === secId) : undefined;
      const wantedType =
        sec?.type === "artist" ? "audio" : sec?.type === "photo" ? "photo" : sec ? "video" : null;
      const entries = playlists
        .filter((pl) => !wantedType || pl.playlistType === wantedType)
        .map(serializePlaylist);
      return Response.json({
        MediaContainer: {
          totalSize: entries.length,
          offset: 0,
          size: entries.length,
          Metadata: entries,
        },
      });
    }
    const plOne = /^\/playlists\/(\d+)$/.exec(path)?.[1];
    if (plOne) {
      const pl = playlists.find((entry) => entry.ratingKey === plOne);
      return pl
        ? metadata([serializePlaylist(pl)])
        : Response.json({ error: "Unknown playlist." }, { status: 404 });
    }
    const plItems = /^\/playlists\/(\d+)\/items$/.exec(path)?.[1];
    if (plItems) {
      const pl = playlists.find((entry) => entry.ratingKey === plItems);
      if (!pl) return Response.json({ error: "Unknown playlist." }, { status: 404 });
      return page(
        req,
        q,
        pl.entries.flatMap(({ id, key }) =>
          items
            .filter((i) => i.ratingKey === key)
            .map((i) => ({ ...decorate(i), ...sectionOf(key), playlistItemID: id })),
        ),
      );
    }
    if (path === "/hubs/search") {
      const query = q.get("query")?.trim().toLowerCase();
      if (!query) return Response.json({ error: "Supply a search query." }, { status: 400 });
      // A real PMS answers with three of each kind unless it is asked for more.
      const limit = unsigned(q.get("limit") ?? "3") ?? 3;
      const matches = items.filter((i) => i.title.toLowerCase().includes(query));
      const Hub = Array.from(hubTitles).flatMap(([type, title]) => {
        const Metadata = matches
          .filter((i) => i.type === type)
          .slice(0, limit)
          .map(decorate);
        return Metadata.length ? [{ type, title, size: Metadata.length, Metadata }] : [];
      });
      // A real PMS always lists this hub, and leaves it empty unless it is asked for collections.
      const found =
        q.get("includeCollections") === "1"
          ? collections
              .filter((c) => c.title.toLowerCase().includes(query))
              .slice(0, limit)
              .map(collectionEntry)
          : [];
      // The made-up cast is in no real film.
      const people = peopleFound(
        query,
        sections.flatMap(({ key, type, title }) =>
          key !== undefined && title !== undefined && (type === "movie" || type === "show")
            ? [
                {
                  key,
                  title,
                  items: items.filter((i) => i.type === type && !films?.has(i.ratingKey)),
                },
              ]
            : [],
        ),
        limit,
      );
      return Response.json({
        MediaContainer: {
          size: Hub.length + people.length + 1,
          Hub: [
            ...Hub,
            ...people,
            {
              type: "collection",
              title: "Collections",
              size: found.length,
              ...(found.length > 0 ? { Metadata: found } : {}),
            },
          ],
        },
      });
    }
    const section = /^\/library\/sections\/(\d+)\/all$/.exec(path)?.[1];
    const sectionInfo = sections.find((s) => s.key === section);
    if (section && sectionInfo)
      return page(
        req,
        q,
        items
          // The made-up cast is in no real film.
          .filter(
            (i) => i.ratingKey.startsWith(section) && !(q.has("actor") && films?.has(i.ratingKey)),
          )
          .map(decorate)
          .filter(rowFilter(q, sectionInfo.type)),
        q.get("includeMeta") === "1"
          ? { Meta: browseMeta(section, sectionInfo.type ?? "") }
          : undefined,
      );
    if (match && items.some((i) => i.ratingKey === match[1]))
      return metadata(
        items
          .filter((i) => (match[2] ? i.parentRatingKey === match[1] : i.ratingKey === match[1]))
          .map((i) => ({
            ...decorate(i),
            ...sectionOf(i.ratingKey),
            ...(match[2] || films?.has(i.ratingKey) ? {} : credit(i, items)),
          })),
      );
    return guide(path, url);
  };
}

const fixture = (name: string) => Bun.file(new URL("../fixtures/" + name, import.meta.url));
/** The part at an address and its file, if it is one of a song. */
export function songFile(path: string) {
  const part = /^\/library\/parts\/(\d+)\//.exec(path)?.[1] ?? "";
  const isSong = path === partKey(part) && songLength(`/library/metadata/${part}`) !== undefined;
  return isSong ? { part, file: fixture("tone.mp3") } : undefined;
}
const clip = (i: number) => fixture(`clip${i % 4}.mpegts`);
const png = (data: Buffer<ArrayBuffer>) =>
  new Response(data, { headers: { "Content-Type": "image/png" } });
const jpeg = async (data: Buffer<ArrayBuffer>) =>
  new Response(await new Bun.Image(data).jpeg({ quality: 90 }).blob(), {
    headers: { "Content-Type": "image/jpeg" },
  });
function photo(q: URLSearchParams, format: "png" | "svg") {
  const width = Number(q.get("width") ?? 320),
    height = Number(q.get("height") ?? 180),
    blur = Number(q.get("blur") ?? 0);
  if (
    ![width, height].every((n) => Number.isInteger(n) && n > 0 && n <= 8192) ||
    !Number.isFinite(blur) ||
    blur < 0 ||
    blur > 100
  )
    return Response.json({ error: "Invalid dimensions or blur" }, { status: 400 });
  if (format === "png") {
    const source = q.get("url") ?? "";
    if (source.includes("/clearLogo/") && q.get("format") === "png")
      return png(logoPng(width, height));
    const art = artworkPng(source, width, height, blur);
    return /^jpe?g$/.test(q.get("format") ?? "") ? jpeg(art) : png(art);
  }
  return new Response(
    `<svg xmlns="http://www.w3.org/2000/svg" width="${width}" height="${height}" viewBox="0 0 320 180"><filter id="b"><feGaussianBlur stdDeviation="${blur}"/></filter><circle cx="160" cy="90" r="72" filter="url(#b)"/></svg>`,
    { headers: { "Content-Type": "image/svg+xml" } },
  );
}
/** A film's own picture, fitted inside the size asked for. It ignores `blur`. */
async function filmPicture(q: URLSearchParams, films: Films) {
  const source = q.get("url") ?? "";
  const file = films.picture(
    URL.canParse(source, "http://pms") ? new URL(source, "http://pms").pathname : source,
  );
  const [width, height] = [unsigned(q.get("width")), unsigned(q.get("height"))];
  if (!file || !width || !height) return;
  const image = new Bun.Image(file).resize(width, height, { fit: "inside" });
  const isJpeg = /^jpe?g$/.test(q.get("format") ?? "");
  return new Response(await (isJpeg ? image.jpeg({ quality: 90 }) : image.png()).blob(), {
    headers: { "Content-Type": isJpeg ? "image/jpeg" : "image/png" },
  });
}
/**
 * A song's stream has no picture in it. As on a real server, start.m3u8 leads to a playlist that
 * lists the whole track from the beginning, a second at a time.
 */
async function tone(second: number) {
  const bytes = await fixture(`song${second % 4}.mpegts`).bytes();
  // The clock says where in the track it is, ten seconds on, whatever was asked for before.
  retime(bytes, (10 + second - (1.4 + (second % 4))) * 90_000, new Map());
  return bytes;
}
/** `Range: bytes=a-b` of a text, or all of it. */
function ranged(text: string, range: string | null) {
  const [, from, to] = /^bytes=(\d+)-(\d*)$/.exec(range ?? "") ?? [];
  const headers = { "Content-Type": "application/vnd.apple.mpegurl", "Cache-Control": "no-store" };
  if (from === undefined) return new Response(text, { headers });
  if (Number(from) >= text.length) return new Response(null, { status: 416 });
  const part = text.slice(Number(from), to ? Number(to) + 1 : undefined);
  const end = Number(from) + part.length - 1;
  return new Response(part, {
    status: 206,
    headers: { ...headers, "Content-Range": `bytes ${from}-${end}/${text.length}` },
  });
}
const m3u8 = (lines: readonly string[]) =>
  new Response(lines.join("\n") + "\n", {
    headers: { "Content-Type": "application/vnd.apple.mpegurl", "Cache-Control": "no-store" },
  });
function songStart(q: URLSearchParams, transcodes?: Set<string>) {
  const length = songLength(q.get("path")) ?? 8000;
  const offset = Number(q.get("offset") ?? 0);
  if (!Number.isFinite(offset) || offset < 0 || offset * 1000 >= length)
    return Response.json({ error: "Offset outside the track" }, { status: 416 });
  const session = q.get("session");
  if (session) transcodes?.add(session);
  return m3u8([
    "#EXTM3U",
    "#EXT-X-STREAM-INF:PROGRAM-ID=1,BANDWIDTH=256000",
    `session/${session ?? "none"}/${offset}/index.m3u8?length=${length}`,
  ]);
}
function songList(length: number, from: number, range: string | null) {
  const lines = ["#EXTM3U", "#EXT-X-VERSION:3", "#EXT-X-TARGETDURATION:1"];
  lines.push("#EXT-X-MEDIA-SEQUENCE:0", "#EXT-X-PLAYLIST-TYPE:VOD");
  if (from > 0) lines.push(`#EXT-X-START:TIME-OFFSET=${from}`);
  for (let i = 0; i * 1000 < length; i++) {
    lines.push(`#EXTINF:${(Math.min(1000, length - i * 1000) / 1000).toFixed(6)},`);
    lines.push(`${String(i).padStart(5, "0")}.ts`);
  }
  return ranged([...lines, "#EXT-X-ENDLIST", ""].join("\n"), range);
}
const tsHeaders = { "Content-Type": "video/mp2t" };
/** A live playlist keeps its last minute, so a viewer can go back a little. */
const liveSegments = 30;
async function playlist(
  q: URLSearchParams,
  live: boolean,
  transcodes?: Set<string>,
  film?: ReturnType<Films["stream"]>,
) {
  const offset = Number(q.get("offset") ?? 0);
  const segments = film?.segments ?? 60;
  if (!Number.isFinite(offset) || offset < 0 || offset >= segments * 2)
    return Response.json(
      { error: `Offset outside ${segments * 2} second fixture` },
      { status: 416 },
    );
  // Register before waiting for segments so a concurrent stop or reset wins.
  const session = q.get("session");
  if (session) transcodes?.add(session);
  // As PMS does, a film's playlist is whole whatever the offset, which only says where to start.
  const first = live ? Math.floor(Date.now() / 2000) - liveSegments + 1 : 0;
  const lines = [
    "#EXTM3U",
    "#EXT-X-VERSION:6",
    "#EXT-X-TARGETDURATION:2",
    `#EXT-X-MEDIA-SEQUENCE:${first}`,
  ];
  if (live) lines.push(`#EXT-X-DISCONTINUITY-SEQUENCE:${Math.floor(first / 4)}`);
  else if (offset > 0) lines.push(`#EXT-X-START:TIME-OFFSET=${offset}`);
  // The four pre-encoded segments share one continuous eight-second timeline.
  if (q.get("waitForSegments") === "1")
    await Promise.all([0, 1, 2, 3].map((i) => clip(i).arrayBuffer()));
  const of = session ? `?session=${encodeURIComponent(session)}` : "";
  for (let i = first; i < (live ? first + liveSegments : segments); i++) {
    if (!film && i > first && i % 4 === 0) lines.push("#EXT-X-DISCONTINUITY");
    // Live segments are numbered by the clock, two seconds each.
    if (live) lines.push(`#EXT-X-PROGRAM-DATE-TIME:${new Date(i * 2000).toISOString()}`);
    lines.push(
      "#EXTINF:2.000,",
      film ? `/video/films/${film.id}/${i}.ts${of}` : `/video/segments/${i}.ts${of}`,
    );
  }
  if (!live) lines.push("#EXT-X-ENDLIST");
  return new Response(lines.join("\n") + "\n", {
    headers: { "Content-Type": "application/vnd.apple.mpegurl", "Cache-Control": "no-store" },
  });
}
const knownPlatforms = new Set(["web", "chrome", "safari", "firefox", "ios", "tvos", "android"]);
/** Sessions streaming now, and sessions the transcoder has decided how to play. */
type Transcoder = { readonly transcodes: Set<string>; readonly decided: Set<string> };
/** Whether `path` is a piece of a stream. */
export const isPiece = (path: string) => /^\/video\/(segments|films\/[^/]+)\/\d+\.ts$/.test(path);
export async function streams(
  url: URL,
  transcoder?: Transcoder,
  range: string | null = null,
  films?: Films,
  /** `X-Plex-Client-Profile-Extra`, which clients send as a header or in the address. */
  profile = url.searchParams.get("X-Plex-Client-Profile-Extra") ?? "",
) {
  const path = url.pathname;
  const session = url.searchParams.get("session");
  if (isPiece(path) && session && transcoder && !transcoder.transcodes.has(session))
    return new Response(null, { status: 404 });
  const segment = films?.segment(path);
  if (segment) return new Response(segment, { headers: tsHeaders });
  if (films && path === "/photo/:/transcode") {
    const shown = await filmPicture(url.searchParams, films);
    if (shown) return shown;
  }
  const picture = films?.picture(path);
  if (picture) return new Response(Bun.file(picture));
  if (
    path === "/video/:/transcode/universal/decision" ||
    path === "/music/:/transcode/universal/decision"
  ) {
    // PMS has no format of its own to convert music to over HLS, so the client has to name one.
    if (path.startsWith("/music/") && !/type=musicProfile[^)]*protocol=hls/.test(profile))
      return Response.json({
        MediaContainer: {
          size: 1,
          generalDecisionCode: 2000,
          generalDecisionText: "Neither direct play nor conversion is available.",
          transcodeDecisionCode: 4005,
          transcodeDecisionText:
            "Cannot convert this item. No conversion profile found for protocol hls.",
        },
      });
    if (session) transcoder?.decided.add(session);
    return Response.json({
      MediaContainer: {
        size: 1,
        generalDecisionCode: 1001,
        generalDecisionText: "Direct play not available; Conversion OK.",
        transcodeDecisionCode: 1001,
        transcodeDecisionText: "Direct play not available; Conversion OK.",
      },
    });
  }
  if (path === transcode || path === "/music/:/transcode/universal/start.m3u8") {
    // It judges the client by name too, and refuses platforms it does not know.
    const platform = url.searchParams.get("X-Plex-Platform");
    if (platform !== null && !knownPlatforms.has(platform.toLowerCase()))
      return Response.json({ error: `Unknown platform "${platform}"` }, { status: 400 });
    // A real PMS refuses a session's stream until that same session has asked for a decision.
    if (session && transcoder && !transcoder.decided.has(session))
      return Response.json(
        { error: "Ask /transcode/universal/decision for this session first" },
        { status: 400 },
      );
    if (path !== transcode) return songStart(url.searchParams, transcoder?.transcodes);
    const live = url.searchParams.get("path")?.startsWith("/livetv/sessions/") ?? false;
    return playlist(
      url.searchParams,
      live,
      transcoder?.transcodes,
      films?.stream(url.searchParams.get("path")),
    );
  }
  if (
    path === "/video/:/transcode/universal/stop" ||
    path === "/music/:/transcode/universal/stop"
  ) {
    if (!session)
      return Response.json({ error: "Supply the transcode session ID." }, { status: 400 });
    transcoder?.transcodes.delete(session);
    return new Response(null, { status: 200 });
  }
  if (path === "/livetv/301/live.m3u8") return playlist(url.searchParams, true);
  const index = /^\/video\/segments\/(\d+)\.ts$/.exec(path)?.[1];
  if (index && Number.isSafeInteger(Number(index)))
    return new Response(clip(Number(index)), { headers: tsHeaders });
  const [, from, song] =
    /^\/music\/:\/transcode\/universal\/session\/[^/]+\/([\d.]+)\/(index\.m3u8|\d+\.ts)$/.exec(
      path,
    ) ?? [];
  if (song === "index.m3u8")
    return songList(Number(url.searchParams.get("length")), Number(from), range);
  if (song) {
    const second = Number.parseInt(song, 10);
    // What lies before the place it was started from was never made: one empty packet.
    const made = second >= Math.floor(Number(from));
    return new Response(
      made ? await tone(second) : new Uint8Array(188).fill(0xff).with(0, 0x47).with(1, 0x1f),
      {
        headers: tsHeaders,
      },
    );
  }
  if (path === "/livetv/301/live.ts")
    return new Response(tunerStream(clip), { headers: tsHeaders });
  if (path === "/photo/:/transcode") return photo(url.searchParams, "png");
  if (path === "/fixtures/photo.svg") return photo(url.searchParams, "svg");
  if (/^\/library\/(?:metadata|collections)\/[^/]+\/thumb\/\d+$/.test(path))
    return png(artworkPng(path, 400, 600));
  if (
    sections.some(
      (s) => s.updatedAt && path === `/library/sections/${s.key}/composite/${s.updatedAt}`,
    )
  )
    return png(artworkPng(path, 400, 600));
  if (/^\/library\/metadata\/[^/]+\/clearLogo\/\d+$/.test(path)) return png(logoPng(900, 300));
  if (path === "/fixtures/still.png") return new Response(fixture("still.png"));
  if (path === "/fixtures/tone.mp3")
    return new Response(fixture("tone.mp3"), { headers: { "Content-Type": "audio/mpeg" } });
}
