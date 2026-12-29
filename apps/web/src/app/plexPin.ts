/** The PIN Plex signs a browser in with. */
import type { Pin } from "../client/auth";

export const freshEnough = (pin: Pin, requestedAt: number) => {
  const now = Date.now();
  if (now - requestedAt >= 5 * 60 * 1000) return false;
  if (pin.expiresAt !== undefined && Date.parse(pin.expiresAt) - now <= 60_000) return false;
  return true;
};
