/** A PIN asked for before the viewer presses Sign in with Plex. */
import { type Effect, Result } from "effect";
import { useEffect, useRef } from "react";
import type { Pin } from "../client/auth";
import { Endpoints } from "../client/config";
import type { WebClient } from "../client/index";
import { EmulatorSwitch } from "./emulatorSwitch";
import { makeClient } from "./firstScreen";
import { freshEnough } from "./plexPin";
import { runResult } from "./run";

const prefetchedForMs = 5 * 60 * 1000;

/** A PIN, and the client that asked for it. */
export type AskedPin = { readonly client: WebClient; readonly pin: Pin };

type Prefetched = {
  readonly client: WebClient;
  readonly promise: Promise<Result.Result<Pin, Effect.Error<ReturnType<WebClient["createPin"]>>>>;
  pin: Pin | undefined;
  readonly requestedAt: number;
};

/**
 * Asks Plex for a PIN while the viewer is signed out, so that "Sign in with Plex" opens at once.
 * The answer takes that PIN: at once if it is there, which keeps the window Plex opens in from
 * being blocked, else a promise of it. `undefined` means that a new one is needed.
 */
export function usePrefetchedPin(isSignedOut: boolean) {
  const prefetched = useRef<Prefetched | null>(null);
  useEffect(() => {
    if (!isSignedOut) {
      prefetched.current = null;
      return;
    }
    if (EmulatorSwitch.offered(window.location.search) !== undefined) return;
    const existing = prefetched.current;
    if (existing && Date.now() - existing.requestedAt < prefetchedForMs) return;
    const client = makeClient(Endpoints.live());
    const promise = runResult(client.createPin({ strong: true }));
    const entry: Prefetched = { client, promise, pin: undefined, requestedAt: Date.now() };
    prefetched.current = entry;
    void promise.then((result) => {
      if (prefetched.current === entry && Result.isSuccess(result)) entry.pin = result.success;
    });
  }, [isSignedOut]);

  return (): AskedPin | Promise<AskedPin | undefined> | undefined => {
    const taken = prefetched.current;
    prefetched.current = null;
    if (taken === null) return undefined;
    const { client, pin, promise, requestedAt } = taken;
    if (pin !== undefined && freshEnough(pin, requestedAt)) return { client, pin };
    if (Date.now() - requestedAt >= prefetchedForMs) return undefined;
    return promise.then((result) =>
      Result.isSuccess(result) && freshEnough(result.success, requestedAt)
        ? { client, pin: result.success }
        : undefined,
    );
  };
}
