import { Effect, Result, Schema as S } from "effect";
import type { PlexContext } from "./config";
import { HomePinRejected, type HttpStatusError, XmlMalformed } from "./errors";
import { requestJson, requestText } from "./http";
import { Lenient } from "./lenient";
import { Xml } from "./xml";

/** One profile of a Plex Home, from `GET /api/v2/home/users`. */
export const HomeUser = S.Struct({
  id: S.Int,
  uuid: S.String,
  title: S.String,
  username: S.optionalKey(S.NullOr(S.String)),
  friendlyName: S.optionalKey(S.NullOr(S.String)),
  thumb: S.optionalKey(S.String),
  /** A PIN is required to switch to this profile. */
  protected: S.optionalKey(S.Boolean),
  admin: S.optionalKey(S.Boolean),
  restricted: S.optionalKey(S.Boolean),
});
export type HomeUser = typeof HomeUser.Type;

const HomeUsers = S.Struct({
  id: S.Int,
  name: S.String,
  users: S.Array(S.Unknown),
});
const decodeHomeUser = Lenient.decoder(HomeUser);

/** The account is either in a Plex Home with switchable profiles, or it is not. */
export type PlexHome =
  | { readonly kind: "NoHome" }
  | {
      readonly kind: "Home";
      readonly id: number;
      readonly name: string;
      readonly users: readonly HomeUser[];
    };

const Switched = S.Struct({ authToken: S.String });

/** Plex Home profiles: list them and trade the current token for another profile's. */
export const Home = {
  /** Display name: the friendly name, else the profile title. */
  label: (user: HomeUser) =>
    user.friendlyName !== undefined && user.friendlyName !== null && user.friendlyName !== ""
      ? user.friendlyName
      : user.title,

  /** `GET https://plex.tv/api/v2/home/users`. Accounts outside a Home answer 400/404: `NoHome`. */
  users: (ctx: PlexContext, token: string) =>
    requestJson(
      "List Plex Home profiles",
      new URL("/api/v2/home/users", ctx.endpoints.plexTv),
      HomeUsers,
      { identity: ctx.identity, token },
    ).pipe(
      Effect.map((home): PlexHome => ({
        kind: "Home",
        ...home,
        users: Lenient.each(decodeHomeUser, home.users),
      })),
      Effect.catchTag("HttpStatusError", (error) =>
        error.status === 400 || error.status === 404
          ? Effect.succeed<PlexHome>({ kind: "NoHome" })
          : Effect.fail(error),
      ),
    ),

  /**
   * `POST https://plex.tv/api/v2/home/users/{uuid}/switch[?pin=]`: the profile's own token.
   * A refused PIN (401/403) is `HomePinRejected`; the current session stays signed in.
   */
  switchUser: (ctx: PlexContext, token: string, user: HomeUser, pin?: string) => {
    const url = new URL(
      `/api/v2/home/users/${encodeURIComponent(user.uuid)}/switch`,
      ctx.endpoints.plexTv,
    );
    if (pin !== undefined) url.searchParams.set("pin", pin);
    return requestJson(`Switch to Plex Home profile ${user.title}`, url, Switched, {
      identity: ctx.identity,
      token,
      method: "POST",
    }).pipe(
      Effect.map((switched) => switched.authToken),
      Effect.catchTag(
        "HttpStatusError",
        (error): Effect.Effect<never, HttpStatusError | HomePinRejected> =>
          error.status === 401 || error.status === 403
            ? Effect.fail(
                new HomePinRejected({
                  uuid: user.uuid,
                  message: `Plex did not accept ${pin === undefined ? "the switch" : "that PIN"} for ${Home.label(user)}. You are still signed in as before; check the PIN and try again.`,
                }),
              )
            : Effect.fail(error),
      ),
    );
  },
} as const;

/** A Plex friend who can be invited to Watch Together, from plex.tv `<User>` elements. */
export const Friend = S.Struct({
  id: S.FiniteFromString.check(S.isInt()),
  title: S.String,
  username: S.optionalKey(S.String),
  thumb: S.optionalKey(S.String),
});
export type Friend = typeof Friend.Type;

/**
 * `/api/users` as read: invitable friends, plus the account ids of the Plex Home Guest
 * (`guest="1"`), who is never a friend to invite from either source.
 */
export type PlexTvFriends = {
  readonly friends: readonly Friend[];
  readonly guestIds: ReadonlySet<number>;
};

const decodeFriend = S.decodeUnknownResult(Friend);
const isGuest = S.is(S.Struct({ guest: S.Literals(["1", "true"]) }));
const decodeGuestId = S.decodeUnknownResult(S.Struct({ id: S.FiniteFromString.check(S.isInt()) }));

/** One `allFriendsV2` entry from the plex.tv Community GraphQL API. */
const CommunityFriend = S.Struct({
  user: S.Struct({
    /** The numeric plex.tv account id, the same one `/api/users` lists. */
    idRaw: S.Union([S.Int, S.FiniteFromString.check(S.isInt())]),
    displayName: S.optionalKey(S.NullOr(S.String)),
    username: S.optionalKey(S.NullOr(S.String)),
    avatar: S.optionalKey(S.NullOr(S.String)),
  }),
});
const decodeCommunityFriend = Lenient.decoder(CommunityFriend);
const CommunityFriends = S.Struct({
  data: S.Struct({ allFriendsV2: S.Array(S.Unknown) }),
});
const allFriendsQuery =
  "query GetAllFriends { allFriendsV2 { user { avatar displayName id username idRaw } createdAt } }";

const present = (value: string | null | undefined) =>
  value === undefined || value === null || value === "" ? undefined : value;

/** A Community friend as a Friend, unless it has no name to show. */
function fromCommunity(entry: unknown): readonly Friend[] {
  const decoded = decodeCommunityFriend(entry);
  if (Result.isFailure(decoded)) return [];
  const { idRaw, displayName, username, avatar } = decoded.success.user;
  const title = present(displayName) ?? present(username);
  if (title === undefined) return [];
  const name = present(username);
  const thumb = present(avatar);
  return [
    {
      id: idRaw,
      title,
      ...(name === undefined ? {} : { username: name }),
      ...(thumb === undefined ? {} : { thumb }),
    },
  ];
}

/** Plex account avatars come from plex.tv's CDN; anything that is not https is never loaded. */
export const Avatar = {
  httpsOnly: (url: string | undefined) =>
    url !== undefined && url.startsWith("https://") ? url : undefined,
} as const;

export const Friends = {
  /**
   * Friends from plex.tv XML; entries missing an id or title are skipped, never guessed. The
   * Plex Home Guest is left out, and its id kept so other sources can leave it out too.
   */
  parse: (xml: string): Result.Result<PlexTvFriends, string> =>
    Result.map(Xml.elements(xml, "User"), (users) => {
      const friends: Friend[] = [];
      const guestIds = new Set<number>();
      for (const attributes of users) {
        if (isGuest(attributes)) {
          const guest = decodeGuestId(attributes);
          if (Result.isSuccess(guest)) guestIds.add(guest.success.id);
          continue;
        }
        const decoded = decodeFriend(attributes);
        if (Result.isSuccess(decoded)) friends.push(decoded.success);
      }
      return { friends, guestIds };
    }),

  /**
   * plex.tv and Community friends as one list, by numeric account id: plex.tv's entry wins a
   * duplicate, and any id plex.tv marks as the Home Guest is left out of both.
   */
  merge: (plexTv: PlexTvFriends, community: readonly Friend[]): readonly Friend[] => {
    const seen = new Set<number>(plexTv.guestIds);
    return [...plexTv.friends, ...community].filter((friend) => {
      if (seen.has(friend.id)) return false;
      seen.add(friend.id);
      return true;
    });
  },

  /** Avatar URL, only when it is https (plex.tv serves avatars from its CDN). */
  avatar: (friend: Friend) => Avatar.httpsOnly(friend.thumb),

  /**
   * Friends from `GET https://plex.tv/api/users` and the Community API's `allFriendsV2`,
   * merged by account id without the Plex Home Guest. Either source alone is enough: only when
   * both fail does this fail, with the plex.tv error.
   */
  list: (ctx: PlexContext, token: string) =>
    Effect.all(
      [Effect.result(Friends.plexTv(ctx, token)), Effect.result(Friends.community(ctx, token))],
      {
        concurrency: 2,
      },
    ).pipe(
      Effect.flatMap(([plexTv, community]) =>
        Result.isSuccess(plexTv)
          ? Effect.succeed(
              Friends.merge(
                plexTv.success,
                Result.getOrElse(community, () => []),
              ),
            )
          : Result.isSuccess(community)
            ? Effect.succeed(community.success)
            : Effect.fail(plexTv.failure),
      ),
    ),

  /**
   * `POST https://community.plex.tv/api` (`<emulator>/community/api`): the account's friends
   * through GraphQL, with the account token.
   */
  community: (ctx: PlexContext, token: string) =>
    requestJson("List Plex Community friends", new URL(ctx.endpoints.community), CommunityFriends, {
      identity: ctx.identity,
      token,
      method: "POST",
      body: { query: allFriendsQuery, operationName: "GetAllFriends" },
    }).pipe(Effect.map((r): readonly Friend[] => r.data.allFriendsV2.flatMap(fromCommunity))),

  /**
   * `GET https://plex.tv/api/users`. The local emulator has no friends API; there a 404 is an
   * empty list so room creation still works.
   */
  plexTv: (ctx: PlexContext, token: string) => {
    const op = "List Plex friends";
    return requestText(op, new URL("/api/users", ctx.endpoints.plexTv), {
      identity: ctx.identity,
      token,
      accept: "application/xml",
    }).pipe(
      Effect.flatMap((xml) =>
        Effect.fromResult(Friends.parse(xml)).pipe(
          Effect.mapError(
            (why) =>
              new XmlMalformed({
                operation: op,
                message:
                  "Plex gave a friends list that Multiplex does not understand. You can still create a room and share its link.",
                detail: `${op}: XML that could not be read (${why})`,
              }),
          ),
        ),
      ),
      Effect.catchTag("HttpStatusError", (error) =>
        error.status === 404 && ctx.endpoints.kind === "Emulator"
          ? Effect.succeed<PlexTvFriends>({ friends: [], guestIds: new Set() })
          : Effect.fail(error),
      ),
    );
  },
} as const;
