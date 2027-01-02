import { Result, Schema as S } from "effect";
import { artworkOf, type EmulateFixture } from "./catalog";
import type { Films } from "./films";
import { machineIdentifier } from "./media";

export const archiveIdentifier = "multiplex-archive-pms";

const SettingEntry = S.Struct({
  id: S.String,
  type: S.String,
  value: S.String,
  hidden: S.Boolean,
  updatedAt: S.optionalKey(S.Number),
});
const SettingsEnvelope = S.Struct({ value: S.String });
const GraphqlRequest = S.Struct({
  query: S.String,
  operationName: S.optionalKey(S.String),
});
const parseEnvelope = S.decodeUnknownResult(S.fromJsonString(SettingsEnvelope));
const parseEntries = S.decodeUnknownResult(S.fromJsonString(S.Array(SettingEntry)));
const parseGraphql = S.decodeUnknownResult(S.fromJsonString(GraphqlRequest));

interface StoredWatchlistItem {
  ratingKey: string;
  guid: string;
  type: string;
  title: string;
  year?: number;
  thumb: string;
  art: string;
}

function defaultWatchlist(fixture: EmulateFixture, films?: Films): StoredWatchlistItem[] {
  if (films)
    return films.entries.slice(-4).map(({ ratingKey, guid, type, title, year, thumb, art }) => ({
      ratingKey,
      guid,
      type,
      title,
      year,
      thumb,
      art,
    }));
  const base: StoredWatchlistItem[] = [
    {
      ratingKey: "102",
      guid: "plex://movie/102",
      type: "movie",
      title: "Afterglow",
      year: 2025,
      thumb: artworkOf("metadata", "102"),
      art: artworkOf("metadata", "102"),
    },
  ];
  if (fixture !== "stress") return base;
  return [
    ...base,
    {
      ratingKey: "103",
      guid: "plex://movie/103",
      type: "movie",
      title: "X",
      year: 1999,
      thumb: artworkOf("metadata", "103"),
      art: artworkOf("metadata", "103"),
    },
    {
      ratingKey: "999",
      guid: "plex://movie/999-unavailable",
      type: "movie",
      title: "Distant Horizon: The Long Unavailable Watchlist Title",
      year: 2027,
      thumb: artworkOf("metadata", "999"),
      art: artworkOf("metadata", "999"),
    },
  ];
}

interface StoredSetting {
  id: string;
  type: string;
  value: string;
  hidden: boolean;
  updatedAt: number;
}

function defaultSettings(fixture: EmulateFixture): StoredSetting[] {
  return [
    {
      id: "experience",
      type: "json",
      value: JSON.stringify({
        sidebarSettings: {
          hasCompletedSetup: true,
          pinnedSources: [
            {
              key: `source--movies--${machineIdentifier}--com.plexapp.plugins.library--1`,
              sourceType: "movies",
              machineIdentifier,
              providerIdentifier: "com.plexapp.plugins.library",
              directoryID: "1",
              title: "Movies",
              serverFriendlyName: "Multiplex Local",
              isFullOwnedServer: true,
            },
            {
              key: `source--tv--${machineIdentifier}--com.plexapp.plugins.library--2`,
              sourceType: "tv",
              machineIdentifier,
              providerIdentifier: "com.plexapp.plugins.library",
              directoryID: "2",
              title: "TV Shows",
              serverFriendlyName: "Multiplex Local",
              isFullOwnedServer: true,
            },
            // The shared server is real there, so it has a library to pin.
            ...(fixture === "stress"
              ? [
                  {
                    key: `source--movies--${archiveIdentifier}--com.plexapp.plugins.library--1`,
                    sourceType: "movies",
                    machineIdentifier: archiveIdentifier,
                    providerIdentifier: "com.plexapp.plugins.library",
                    directoryID: "1",
                    title: "Movies",
                    serverFriendlyName: "Multiplex Archive",
                    isFullOwnedServer: false,
                  },
                ]
              : []),
          ],
        },
      }),
      hidden: true,
      updatedAt: 1700000000,
    },
  ];
}

function profile(id: number, admin: boolean) {
  return {
    id,
    uuid: `user-${id}`,
    username: `viewer${id}`,
    title: `Viewer ${id}`,
    friendlyName: `Viewer ${id}`,
    thumb: "/fixtures/still.png",
    admin,
    protected: !admin,
    restricted: !admin,
  };
}

const guestId = (homeId: number) => 1_000_000_000 + homeId;

/** The Guest of a Plex Home: nobody asks for a PIN, and no server is shared with it. */
function guestProfile(id: number) {
  return {
    ...profile(id, false),
    username: "",
    title: "Guest",
    friendlyName: "Guest",
    protected: false,
    guest: true,
  };
}

function user(
  who: ReturnType<typeof profile>,
  authToken: string,
  homeSize: number,
  settings: readonly StoredSetting[],
) {
  const { id, admin } = who;
  return {
    authToken,
    email: `viewer${id}@example.invalid`,
    locale: "en",
    confirmed: true,
    joinedAt: 1700000000,
    emailOnlyAuth: false,
    hasPassword: false,
    anonymous: false,
    home: true,
    guest: false,
    homeSize,
    homeAdmin: admin,
    maxHomeSize: homeSize,
    rememberExpiresAt: 4102444800,
    adsConsent: null,
    adsConsentSetAt: null,
    adsConsentReminderAt: null,
    attributionPartner: null,
    settings,
    subscription: {
      active: true,
      status: "Active",
      features: [],
      subscribedAt: null,
      paymentService: null,
      plan: null,
    },
    profile: {
      autoSelectAudio: true,
      defaultAudioAccessibility: 0,
      defaultAudioLanguage: null,
      defaultAudioLanguages: null,
      defaultSubtitleLanguage: null,
      defaultSubtitleLanguages: null,
      autoSelectSubtitle: 0,
      defaultSubtitleAccessibility: 0,
      defaultSubtitleForced: 0,
      watchedIndicator: 0,
      mediaReviewsVisibility: 0,
      mediaReviewsLanguages: null,
    },
    ...who,
  };
}

/** A shared server hands each account its own token, which names both. */
export const ArchiveToken = {
  of: (accountToken: string) => `archive.${accountToken}`,
  /** Which server a token asks for, and the account behind it. */
  resolve: (token: string, fixture: EmulateFixture) =>
    fixture === "stress" && token.startsWith("archive.")
      ? { machineIdentifier: archiveIdentifier, token: token.slice("archive.".length) }
      : { machineIdentifier, token },
} as const;

export function resources(
  url: URL,
  accessToken: string,
  stale: boolean,
  fixture: EmulateFixture = "default",
) {
  const address = url.hostname;
  const protocol = url.protocol === "https:" ? "https" : "http";
  const defaultPort = protocol === "https" ? 443 : 80;
  const port = stale ? 1 : Number(url.port) || defaultPort;
  const uri = stale ? `${protocol}://${address}:1` : url.origin;
  const date = "2024-01-01T00:00:00Z";
  const primary = {
    name: "Multiplex Local",
    product: "Plex Media Server",
    productVersion: "1.40.0",
    platform: "Linux",
    platformVersion: "1",
    device: "Server",
    clientIdentifier: machineIdentifier,
    createdAt: date,
    lastSeenAt: date,
    provides: "server",
    ownerId: null,
    sourceTitle: null,
    publicAddress: address,
    accessToken,
    owned: true,
    home: false,
    synced: false,
    relay: false,
    presence: !stale,
    httpsRequired: false,
    publicAddressMatches: true,
    connections: [
      {
        protocol,
        address,
        port,
        uri,
        local: true,
        relay: false,
        IPv6: false,
      },
    ],
  };
  const archive = {
    ...primary,
    name: "Multiplex Archive",
    owned: false,
    clientIdentifier: archiveIdentifier,
  };
  // The stale fixture models one unreachable server. Healthy discovery also
  // advertises a shared server whose identity must be independently verified.
  if (stale) return [primary];
  if (fixture !== "stress") return [primary, archive];
  return [
    primary,
    // Here the shared server is real: its own token answers as itself, with the same library.
    { ...archive, accessToken: ArchiveToken.of(accessToken) },
    {
      ...primary,
      name: "Unreachable Home NAS (Offline Stress Test)",
      owned: false,
      presence: true,
      accessToken: "stress-offline-nas",
      clientIdentifier: "multiplex-offline-nas",
    },
  ];
}
export function auth(fixture: EmulateFixture = "default", films?: Films, hasGuest = false) {
  const pins = new Map<
    string,
    {
      id: number;
      code: string;
      authToken: string | null;
      expiresAt: string;
      clientIdentifier: string;
    }
  >();
  const tokens = new Map<string, number>();
  // Keep each approved account's managed profile separate from other PIN sign-ins.
  const homes = new Map<number, number>();
  const userSettings = new Map<number, StoredSetting[]>();
  const userWatchlists = new Map<number, StoredWatchlistItem[]>();
  /** Every profile of a Home, the owner's first. */
  const profilesOf = (homeId: number) => [
    profile(homeId, true),
    profile(2_000_000_000 - homeId, false),
    ...(hasGuest ? [guestProfile(guestId(homeId))] : []),
  ];
  const isGuest = (id: number) => {
    const homeId = homes.get(id);
    return homeId !== undefined && id === guestId(homeId);
  };
  /** Whether it is an account of its own, and no profile that somebody else manages. */
  const isOwner = (id: number) => (homes.get(id) ?? id) === id;
  function settingsFor(id: number): StoredSetting[] {
    let existing = userSettings.get(id);
    if (!existing) {
      existing = defaultSettings(fixture);
      userSettings.set(id, existing);
    }
    return existing;
  }
  function watchlistFor(id: number): StoredWatchlistItem[] {
    let existing = userWatchlists.get(id);
    if (!existing) {
      existing = defaultWatchlist(fixture, films);
      userWatchlists.set(id, existing);
    }
    return existing;
  }
  async function account(req: Request, url: URL, id: number, token: string) {
    const homeId = homes.get(id) ?? id;
    const users = profilesOf(homeId);
    const path = url.pathname;
    if (req.method === "GET" || req.method === "HEAD") {
      const self = users.find((entry) => entry.id === id);
      if (path === "/api/v2/user" && self)
        return Response.json(user(self, token, users.length, settingsFor(id)));
      if (path === "/api/users")
        return new Response(
          '<MediaContainer size="2"><User id="81" title="Sam &amp; Jo" username="samjo" thumb="/fixtures/still.png" /><User id="82" title="Alex" username="alex" thumb="/fixtures/still.png" /></MediaContainer>',
          { headers: { "Content-Type": "application/xml; charset=utf-8" } },
        );
      if (path === "/library/sections/watchlist/all") {
        const list = watchlistFor(id);
        const startRaw =
          url.searchParams.get("X-Plex-Container-Start") ??
          req.headers.get("X-Plex-Container-Start") ??
          "0";
        const sizeRaw =
          url.searchParams.get("X-Plex-Container-Size") ??
          req.headers.get("X-Plex-Container-Size") ??
          String(list.length);
        const offset = /^\d+$/.test(startRaw) ? Number(startRaw) : NaN;
        const limit = /^\d+$/.test(sizeRaw) ? Number(sizeRaw) : NaN;
        if (!Number.isSafeInteger(offset) || !Number.isSafeInteger(limit))
          return Response.json(
            { error: "Container start and size must be nonnegative integers." },
            { status: 400 },
          );
        const slice = list.slice(offset, offset + limit);
        return Response.json({
          MediaContainer: {
            librarySectionID: "watchlist",
            librarySectionTitle: "Watchlist",
            identifier: "tv.plex.provider.discover",
            offset,
            totalSize: list.length,
            size: slice.length,
            Metadata: slice,
          },
        });
      }
    }
    if (
      req.method === "PUT" &&
      (path === "/actions/addToWatchlist" || path === "/actions/removeFromWatchlist")
    ) {
      const ratingKey = url.searchParams.get("ratingKey")?.trim();
      if (!ratingKey)
        return Response.json({ error: "Supply a Discover ratingKey." }, { status: 400 });
      const list = watchlistFor(id);
      if (path === "/actions/addToWatchlist") {
        if (!list.some((entry) => entry.ratingKey === ratingKey)) {
          list.unshift({
            ratingKey,
            guid: `plex://movie/${ratingKey}`,
            type: "movie",
            title: ratingKey === "101" ? "First Light" : `Title ${ratingKey}`,
            year: 2024,
            thumb: artworkOf("metadata", ratingKey),
            art: artworkOf("metadata", ratingKey),
          });
        }
      } else {
        const idx = list.findIndex((entry) => entry.ratingKey === ratingKey);
        if (idx >= 0) list.splice(idx, 1);
      }
      return new Response(null, { status: 200 });
    }
    if (req.method === "POST" && path === "/community/api") {
      const gql = parseGraphql(await req.text());
      if (Result.isFailure(gql) || !gql.success.query.includes("allFriendsV2"))
        return Response.json(
          { errors: [{ message: "Unsupported GraphQL operation." }] },
          { status: 400 },
        );
      return Response.json({
        data: {
          allFriendsV2: [
            {
              user: {
                id: "friend-81",
                idRaw: 81,
                username: "samjo",
                displayName: "Sam & Jo",
                avatar: "/fixtures/still.png",
              },
              createdAt: "2024-01-01T00:00:00Z",
            },
            {
              user: {
                id: "friend-83",
                idRaw: 83,
                username: "jordan",
                displayName: "Jordan",
                avatar: "/fixtures/still.png",
              },
              createdAt: "2024-01-02T00:00:00Z",
            },
          ],
        },
      });
    }
    if (req.method === "POST" && path === "/api/v2/user/settings") {
      const envelope = parseEnvelope(await req.text());
      if (Result.isFailure(envelope))
        return Response.json({ error: "Invalid settings envelope" }, { status: 400 });
      const entries = parseEntries(envelope.success.value);
      if (Result.isFailure(entries))
        return Response.json({ error: "Invalid settings array" }, { status: 400 });
      const next = new Map(settingsFor(id).map((entry) => [entry.id, entry]));
      const now = Math.floor(Date.now() / 1000);
      for (const entry of entries.success) {
        next.set(entry.id, {
          id: entry.id,
          type: entry.type,
          value: entry.value,
          hidden: entry.hidden,
          updatedAt: entry.updatedAt ?? now,
        });
      }
      const updated = Array.from(next.values());
      userSettings.set(id, updated);
      return Response.json({ settings: updated });
    }
    if (!path.startsWith("/api/v2/home/users")) return;
    if (req.method === "GET" && path === "/api/v2/home/users")
      return Response.json({ id: homeId, name: "Multiplex Home", users });
    if (req.method !== "POST") return;
    const uuid = /^\/api\/v2\/home\/users\/([^/]+)\/switch$/.exec(path)?.[1];
    if (!uuid) return;
    const selected = users.find((entry) => entry.uuid === uuid);
    if (!selected) return Response.json({ error: "Unknown home profile." }, { status: 404 });
    if (selected.protected && url.searchParams.get("pin") !== "1234")
      return Response.json({ error: "Supply the correct profile PIN." }, { status: 403 });
    const authToken = `local-token-${selected.id}`;
    homes.set(selected.id, homeId);
    tokens.set(authToken, selected.id);
    // plex.tv answers a switch with the whole profile, not just its token.
    return Response.json(user(selected, authToken, users.length, settingsFor(selected.id)), {
      status: 201,
    });
  }
  function pin(req: Request, path: string) {
    if (path === "/api/v2/pins" && req.method === "POST") {
      const id = pins.size + 1;
      const created = {
        id,
        code: id.toString(36).toUpperCase().padStart(4, "0"),
        authToken: null,
        expiresAt: new Date(Date.now() + 1800000).toISOString(),
        clientIdentifier: req.headers.get("X-Plex-Client-Identifier") ?? "local",
      };
      pins.set(String(id), created);
      return Response.json(created, { status: 201 });
    }
    const key =
      req.method === "GET"
        ? /^\/api\/v2\/pins\/(\d+)$/.exec(path)?.[1]
        : req.method === "POST"
          ? /^\/emulate\/pins\/(\d+)\/approve$/.exec(path)?.[1]
          : undefined;
    if (!key) return;
    const found = pins.get(key);
    if (!found || Date.parse(found.expiresAt) <= Date.now())
      return Response.json({ error: "Unknown or expired PIN" }, { status: 404 });
    if (req.method === "POST") {
      found.authToken = `local-token-${found.id}`;
      tokens.set(found.authToken, found.id);
    }
    return Response.json(found);
  }
  return { pin, tokens, account, isGuest, isOwner };
}
