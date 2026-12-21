import { machineIdentifier } from "./media";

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

function user(id: number, authToken: string, admin: boolean) {
  return {
    ...profile(id, admin),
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
    homeSize: 2,
    homeAdmin: admin,
    maxHomeSize: 2,
    rememberExpiresAt: 4102444800,
    adsConsent: null,
    adsConsentSetAt: null,
    adsConsentReminderAt: null,
    attributionPartner: null,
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
  };
}
export function resources(url: URL, accessToken: string, stale: boolean) {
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
  // The stale fixture models one unreachable server. Healthy discovery also
  // advertises a shared server whose identity must be independently verified.
  return stale
    ? [primary]
    : [
        primary,
        {
          ...primary,
          name: "Multiplex Archive",
          owned: false,
          clientIdentifier: "multiplex-archive-pms",
        },
      ];
}
export function auth() {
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
  function account(req: Request, url: URL, id: number, token: string) {
    const homeId = homes.get(id) ?? id;
    const path = url.pathname;
    if (req.method === "GET" || req.method === "HEAD") {
      if (path === "/api/v2/user") return Response.json(user(id, token, homeId === id));
      if (path === "/api/users")
        return new Response(
          '<MediaContainer size="2"><User id="81" title="Sam &amp; Jo" username="samjo" thumb="/fixtures/still.png" /><User id="82" title="Alex" username="alex" thumb="/fixtures/still.png" /></MediaContainer>',
          { headers: { "Content-Type": "application/xml; charset=utf-8" } },
        );
    }
    if (!path.startsWith("/api/v2/home/users")) return;
    const users = [profile(homeId, true), profile(2_000_000_000 - homeId, false)];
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
    return Response.json({ authToken });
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
  return { pin, tokens, account };
}
