import { Effect, Result, Schema as S } from "effect";
import type { Endpoints, PlexContext } from "./config";
import type { VerifiedServer } from "./discovery";
import { type RequestError, SidebarSettingsUnreadable } from "./errors";
import { requestJson, requestVoid } from "./http";
import type { MediaKind } from "./library";

/** Provider of every Plex Media Server library section. */
const libraryProvider = "com.plexapp.plugins.library";

const JsonObject = S.Record(S.String, S.Unknown);

/**
 * One pinned sidebar source from the account's synced `experience` setting, as Plex Web writes
 * it. Fields this client does not read are kept, so writing a pin back never drops them.
 */
export const PinnedSource = S.StructWithRest(
  S.Struct({
    key: S.optionalKey(S.String),
    sourceType: S.optionalKey(S.String),
    machineIdentifier: S.String,
    providerIdentifier: S.String,
    directoryID: S.String,
    title: S.optionalKey(S.String),
    serverFriendlyName: S.optionalKey(S.String),
    isFullOwnedServer: S.optionalKey(S.Boolean),
  }),
  [JsonObject],
);
export type PinnedSource = typeof PinnedSource.Type;

/** `experience.sidebarSettings`, with every key Plex Web or other clients put there. */
const SidebarSettings = S.StructWithRest(
  S.Struct({
    hasCompletedSetup: S.optionalKey(S.Boolean),
    pinnedSources: S.optionalKey(S.Array(S.Unknown)),
  }),
  [JsonObject],
);

/** The `experience` setting's JSON value: `sidebarSettings`, `homeSettings`, `recentSearches`… */
const Experience = S.StructWithRest(S.Struct({ sidebarSettings: S.optionalKey(SidebarSettings) }), [
  JsonObject,
]);
export type Experience = typeof Experience.Type;

/** `GET /api/v2/user?includeSettings=1`: only `settings` matters here, one entry at a time. */
const UserSettings = S.Struct({ settings: S.optionalKey(S.Array(S.Unknown)) });
const SettingEntry = S.Struct({ id: S.String, type: S.optionalKey(S.String), value: S.Unknown });

const decodeEntry = S.decodeUnknownResult(SettingEntry);
const decodeExperience = S.decodeUnknownResult(S.fromJsonString(Experience));
const decodePinned = S.decodeUnknownResult(PinnedSource);

/** What the account's `experience` setting holds, so a write never clobbers what it cannot read. */
export type ExperienceSetting =
  | { readonly kind: "Unset" }
  | { readonly kind: "Set"; readonly experience: Experience }
  | { readonly kind: "Unreadable"; readonly reason: string };

export type SidebarState = {
  readonly setting: ExperienceSetting;
  /** Decodable pins in the account's order, without duplicates. */
  readonly pinned: readonly PinnedSource[];
};

export type PinAction = "pin" | "unpin";

type Identity = Pick<PinnedSource, "machineIdentifier" | "providerIdentifier" | "directoryID">;

const same = (a: Identity, b: Identity) =>
  a.machineIdentifier === b.machineIdentifier &&
  a.providerIdentifier === b.providerIdentifier &&
  a.directoryID === b.directoryID;

/** Plex Web's `sourceType` for a library section type. */
function sourceType(type: string) {
  switch (type) {
    case "movie":
      return "movies";
    case "show":
      return "tv";
    case "artist":
      return "music";
    default:
      return type;
  }
}

function pinnedOf(experience: Experience): readonly PinnedSource[] {
  const pinned: PinnedSource[] = [];
  for (const entry of experience.sidebarSettings?.pinnedSources ?? []) {
    const decoded = decodePinned(entry);
    if (Result.isSuccess(decoded) && !pinned.some((p) => same(p, decoded.success)))
      pinned.push(decoded.success);
  }
  return pinned;
}

const ExperienceId = S.Struct({ id: S.Literal("experience") });
const isExperienceEntry = S.is(ExperienceId);

/**
 * Fails closed: a body without `settings`, or an `experience` entry this client cannot read,
 * is Unreadable rather than Unset, so a pin write never replaces settings it could not see.
 */
function settingOf(body: typeof UserSettings.Type): ExperienceSetting {
  if (body.settings === undefined) return { kind: "Unreadable", reason: "missing settings array" };
  const matches = body.settings.filter(isExperienceEntry);
  if (matches.length === 0) return { kind: "Unset" };
  if (matches.length > 1) return { kind: "Unreadable", reason: "duplicate experience entries" };
  const entry = decodeEntry(matches[0]);
  if (Result.isFailure(entry)) return { kind: "Unreadable", reason: entry.failure.message };
  if (entry.success.type !== "json")
    return { kind: "Unreadable", reason: `its type is ${entry.success.type ?? "missing"}` };
  const experience = decodeExperience(entry.success.value);
  return Result.isSuccess(experience)
    ? { kind: "Set", experience: experience.success }
    : { kind: "Unreadable", reason: experience.failure.message };
}

const plexWeb = { "X-Plex-Product": "Plex Web" } as const;

/**
 * The account's synced sidebar pins (`experience.sidebarSettings.pinnedSources` on
 * clients.plex.tv), the same list Plex Web shows. Pins are identified by
 * `(machineIdentifier, providerIdentifier, directoryID)`.
 */
export const SidebarPins = {
  /** clients.plex.tv for live plex.tv; any other origin (the emulator) serves both itself. */
  origin: (endpoints: Endpoints) =>
    new URL(endpoints.plexTv).origin === "https://plex.tv"
      ? "https://clients.plex.tv"
      : endpoints.plexTv,

  same,

  /** Whether `pin` is library section `sectionKey` on the server `machineIdentifier`. */
  isSection: (pin: PinnedSource, machineIdentifier: string, sectionKey: string) =>
    same(pin, { machineIdentifier, providerIdentifier: libraryProvider, directoryID: sectionKey }),

  /** The media kind a pin was saved as, for drawing it before its server lists its libraries. */
  mediaKind: (pin: PinnedSource): MediaKind | undefined => {
    switch (pin.sourceType) {
      case "movies":
      case "movie":
        return "movies";
      case "tv":
      case "show":
        return "tv";
      case "music":
      case "artist":
        return "music";
      case "photos":
      case "photo":
        return "photos";
      case "livetv":
        return "liveTv";
      default:
        return undefined;
    }
  },

  /** The pin Plex Web writes for a library section. */
  forSection: (
    server: VerifiedServer,
    section: { readonly key: string; readonly type: string; readonly title: string },
    owned: boolean,
  ): PinnedSource => {
    const type = sourceType(section.type);
    return {
      key: `source--${type}--${server.machineIdentifier}--${libraryProvider}--${section.key}`,
      sourceType: type,
      machineIdentifier: server.machineIdentifier,
      providerIdentifier: libraryProvider,
      directoryID: section.key,
      title: section.title,
      serverFriendlyName: server.name,
      isFullOwnedServer: owned,
    };
  },

  /**
   * The sidebar state a `GET /api/v2/user` body describes. An account without the setting has
   * no pins; a body without `settings` or with a malformed setting is Unreadable.
   */
  parse: (body: typeof UserSettings.Type): SidebarState => {
    const setting = settingOf(body);
    return { setting, pinned: setting.kind === "Set" ? pinnedOf(setting.experience) : [] };
  },

  /**
   * `experience` with `source` pinned (appended, unless already pinned) or unpinned. Every
   * other key, and every pin this client cannot decode, is kept as it was.
   */
  next: (experience: Experience, source: PinnedSource, action: PinAction): Experience => {
    const sidebar = experience.sidebarSettings ?? {};
    const raw = sidebar.pinnedSources ?? [];
    const matches = (entry: unknown) => {
      const decoded = decodePinned(entry);
      return Result.isSuccess(decoded) && same(decoded.success, source);
    };
    const pinnedSources =
      action === "unpin"
        ? raw.filter((entry) => !matches(entry))
        : raw.some(matches)
          ? raw
          : [...raw, source];
    return {
      ...experience,
      sidebarSettings: {
        ...sidebar,
        hasCompletedSetup: sidebar.hasCompletedSetup ?? true,
        pinnedSources,
      },
    };
  },

  /** The pin list with `source` pinned (appended unless present) or unpinned. */
  apply: (
    pinned: readonly PinnedSource[],
    source: PinnedSource,
    action: PinAction,
  ): readonly PinnedSource[] =>
    action === "unpin"
      ? pinned.filter((p) => !same(p, source))
      : pinned.some((p) => same(p, source))
        ? pinned
        : [...pinned, source],

  /** `GET {clients}/api/v2/user` with settings: the account's sidebar as plex.tv has it now. */
  read: (ctx: PlexContext, token: string) => {
    const url = new URL("/api/v2/user", SidebarPins.origin(ctx.endpoints));
    for (const name of [
      "includeSubscriptions",
      "includeProviders",
      "includeSettings",
      "includeSharedSettings",
    ])
      url.searchParams.set(name, "1");
    return requestJson("Load pinned libraries", url, UserSettings, {
      identity: ctx.identity,
      token,
      headers: plexWeb,
    }).pipe(Effect.map(SidebarPins.parse));
  },

  /** The account's pins in order; an account without the setting has none. */
  get: (ctx: PlexContext, token: string) =>
    SidebarPins.read(ctx, token).pipe(Effect.map((state) => state.pinned)),

  /**
   * Pin or unpin `source` and sync it: re-read the latest setting, change only the pins and
   * `POST {clients}/api/v2/user/settings?sharedSettings=1`. Answers the pins now saved.
   */
  toggle: (
    ctx: PlexContext,
    token: string,
    source: PinnedSource,
    action: PinAction,
  ): Effect.Effect<readonly PinnedSource[], RequestError | SidebarSettingsUnreadable> =>
    Effect.gen(function* () {
      const verb = action === "pin" ? "Pin" : "Unpin";
      const op = `${verb} ${source.title ?? `library ${source.directoryID}`}`;
      const { setting } = yield* SidebarPins.read(ctx, token);
      if (setting.kind === "Unreadable")
        return yield* new SidebarSettingsUnreadable({
          message:
            "Your Plex sidebar has settings that Multiplex does not understand, and saving would overwrite them. Your pins are unchanged. Change them in Plex instead.",
          detail: `${op}: ${setting.reason}`,
        });
      const experience = SidebarPins.next(
        setting.kind === "Set" ? setting.experience : {},
        source,
        action,
      );
      const url = new URL("/api/v2/user/settings", SidebarPins.origin(ctx.endpoints));
      url.searchParams.set("sharedSettings", "1");
      yield* requestVoid(op, url, {
        identity: ctx.identity,
        token,
        method: "POST",
        headers: { ...plexWeb, "X-Plex-Session-Identifier": crypto.randomUUID() },
        body: {
          value: JSON.stringify([
            { id: "experience", type: "json", value: JSON.stringify(experience), hidden: true },
          ]),
        },
      });
      return pinnedOf(experience);
    }),
} as const;
