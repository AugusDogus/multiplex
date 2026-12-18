import { Effect, Schema as S } from "effect";
import type { ClientIdentity, EmulatorEndpoints, PlexContext } from "./config";
import { PinExpired } from "./errors";
import { requestJson } from "./http";

export const Pin = S.Struct({
  id: S.Int,
  code: S.String,
  authToken: S.NullOr(S.String),
  expiresAt: S.optionalKey(S.String),
});
export type Pin = typeof Pin.Type;

export const PlexUser = S.Struct({
  id: S.Int,
  uuid: S.String,
  username: S.String,
  title: S.String,
  thumb: S.optionalKey(S.String),
  authToken: S.optionalKey(S.String),
});
export type PlexUser = typeof PlexUser.Type;

/** A signed-in account: the token stays next to the identity that obtained it. */
export type Session = {
  readonly user: PlexUser;
  readonly token: string;
};

const isExpired = (pin: Pin, nowMs: number) =>
  pin.expiresAt !== undefined && Date.parse(pin.expiresAt) <= nowMs;

export const Auth = {
  /** `POST /api/v2/pins`. A non-strong PIN yields the short code users type at plex.tv/link. */
  createPin: (ctx: PlexContext) => {
    const url = new URL("/api/v2/pins", ctx.endpoints.plexTv);
    url.searchParams.set("strong", "false");
    return requestJson("Create Plex PIN", url, Pin, { identity: ctx.identity, method: "POST" });
  },

  /** `GET /api/v2/pins/:id`. */
  checkPin: (ctx: PlexContext, pinId: number) =>
    requestJson("Check Plex PIN", new URL(`/api/v2/pins/${pinId}`, ctx.endpoints.plexTv), Pin, {
      identity: ctx.identity,
    }),

  /** Poll until the PIN is linked, it expires, or `timeoutMs` passes. */
  waitForToken: (
    ctx: PlexContext,
    pinId: number,
    options: { readonly intervalMs: number; readonly timeoutMs: number },
  ) =>
    Effect.gen(function* () {
      const deadline = Date.now() + options.timeoutMs;
      for (;;) {
        const pin = yield* Auth.checkPin(ctx, pinId);
        if (pin.authToken) return pin.authToken;
        if (isExpired(pin, Date.now()) || Date.now() >= deadline)
          return yield* new PinExpired({
            pinId,
            message: `PIN ${pin.code} was not linked before it expired. Nothing was saved; request a new PIN and enter it at plex.tv/link.`,
          });
        yield* Effect.sleep(options.intervalMs);
      }
    }),

  /** `GET /api/v2/user`. */
  user: (ctx: PlexContext, token: string) =>
    requestJson("Load Plex account", new URL("/api/v2/user", ctx.endpoints.plexTv), PlexUser, {
      identity: ctx.identity,
      token,
    }),

  signIn: (ctx: PlexContext, token: string) =>
    Auth.user(ctx, token).pipe(Effect.map((user): Session => ({ user, token }))),

  /**
   * Dev-only: link a PIN on the local emulator, standing in for a human at plex.tv/link.
   * Only accepts emulator endpoints, so it cannot be pointed at live plex.tv.
   */
  approveOnEmulator: (endpoints: EmulatorEndpoints, identity: ClientIdentity, pinId: number) =>
    requestJson(
      "Approve emulator PIN",
      new URL(`/emulate/pins/${pinId}/approve`, endpoints.origin),
      Pin,
      { identity, method: "POST" },
    ),
} as const;
