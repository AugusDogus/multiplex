import { machineIdentifier } from "./media";
export function user(id: number, authToken: string) {
  return {
    id,
    authToken,
    uuid: `user-${id}`,
    username: `viewer${id}`,
    title: `Viewer ${id}`,
    friendlyName: `Viewer ${id}`,
    thumb: "/fixtures/still.png",
    email: `viewer${id}@example.invalid`,
    locale: "en",
    confirmed: true,
    joinedAt: 1700000000,
    emailOnlyAuth: false,
    hasPassword: false,
    protected: false,
    restricted: false,
    anonymous: false,
    home: false,
    guest: false,
    homeSize: 1,
    homeAdmin: true,
    maxHomeSize: 1,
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
  const port = stale ? 1 : Number(url.port);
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
        protocol: "http",
        address,
        port,
        uri: `http://${address}:${port}`,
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
  return { pin, tokens };
}
