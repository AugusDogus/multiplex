import { Effect, Schema as S } from "effect";
import type { ClientIdentity, EmulatorEndpoints, PlexContext } from "./config";
import { PinExpired } from "./errors";
import { requestJson } from "./http";
import { SidebarPins } from "./pinnedSources";

export const Pin = S.Struct({
  id: S.Int,
  code: S.String,
  authToken: S.NullOr(S.String),
  expiresAt: S.optionalKey(S.String),
});
export type Pin = typeof Pin.Type;

const PlexUser = S.Struct({
  id: S.Int,
  uuid: S.String,
  username: S.String,
  title: S.String,
  thumb: S.optionalKey(S.String),
  email: S.optionalKey(S.NullOr(S.String)),
  subscription: S.optionalKey(S.NullOr(S.Struct({ active: S.Boolean }))),
  /** The plan by name, such as "Lifetime Plex Pass". */
  subscriptionDescription: S.optionalKey(S.NullOr(S.String)),
  authToken: S.optionalKey(S.String),
});
type PlexUser = typeof PlexUser.Type;

/** A signed-in account: the token stays next to the identity that obtained it. */
export type Session = {
  readonly user: PlexUser;
  readonly token: string;
};

const isExpired = (pin: Pin, nowMs: number) =>
  pin.expiresAt !== undefined && Date.parse(pin.expiresAt) <= nowMs;

export const Auth = {
  /** `POST /api/v2/pins`. Strong PINs authorize via 1-click Plex OAuth; non-strong yield a 4-char code. */
  createPin: (ctx: PlexContext, options?: { readonly strong?: boolean }) => {
    // Plex's sign-in page looks a strong PIN up at clients.plex.tv. plex.tv has no IPv6 address, so
    // a PIN made there can seem to come from another device, and the page then warns of an attack.
    const url = new URL(
      "/api/v2/pins",
      options?.strong ? SidebarPins.origin(ctx.endpoints) : ctx.endpoints.plexTv,
    );
    url.searchParams.set("strong", options?.strong ? "true" : "false");
    return requestJson("Create Plex PIN", url, Pin, { identity: ctx.identity, method: "POST" });
  },

  /** Official Plex Web OAuth URL for a strong PIN: opens 1-click sign-in with no manual code entry. */
  oauthUrl: (ctx: PlexContext, pin: Pick<Pin, "code">, forwardUrl?: string) => {
    const params = new URLSearchParams({
      clientID: ctx.identity.clientIdentifier,
      code: pin.code,
      "context[device][product]": ctx.identity.product,
    });
    if (forwardUrl !== undefined) params.set("forwardUrl", forwardUrl);
    return `https://app.plex.tv/auth#?${params.toString()}`;
  },

  /** `GET /api/v2/pins/:id`. Strong PIN checks include `code`. */
  checkPin: (ctx: PlexContext, pinId: number, code?: string) => {
    const url = new URL(`/api/v2/pins/${pinId}`, ctx.endpoints.plexTv);
    if (code !== undefined) url.searchParams.set("code", code);
    return requestJson("Check Plex PIN", url, Pin, { identity: ctx.identity });
  },

  /** Poll until the PIN is linked, it expires, or `timeoutMs` passes. */
  waitForToken: (
    ctx: PlexContext,
    pinId: number,
    options: { readonly intervalMs: number; readonly timeoutMs: number; readonly code?: string },
  ) =>
    Effect.gen(function* () {
      const deadline = Date.now() + options.timeoutMs;
      for (;;) {
        // A poll the network dropped (a phone asleep) says nothing about the PIN: ask again.
        const pin = yield* Auth.checkPin(ctx, pinId, options.code).pipe(
          Effect.catchTag("NetworkError", () => Effect.succeed(undefined)),
        );
        if (pin?.authToken) return pin.authToken;
        if ((pin !== undefined && isExpired(pin, Date.now())) || Date.now() >= deadline)
          return yield* new PinExpired({
            pinId,
            message:
              "Plex sign-in expired before it was completed. Nothing was saved; try signing in again.",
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
