/** The PIN Plex signs a browser in with, and the window it is approved in. */
import type { Pin } from "../client/auth";

export const freshEnough = (pin: Pin, requestedAt: number) => {
  const now = Date.now();
  if (now - requestedAt >= 5 * 60 * 1000) return false;
  if (pin.expiresAt !== undefined && Date.parse(pin.expiresAt) - now <= 60_000) return false;
  return true;
};

export function openPlexAuthPopup(url: string): Window | null {
  const width = 620;
  const height = 740;
  const left = Math.max(0, Math.round(window.screenX + (window.outerWidth - width) / 2));
  const top = Math.max(0, Math.round(window.screenY + (window.outerHeight - height) / 2));
  return window.open(
    url,
    "multiplex-plex-auth",
    `popup=yes,width=${width},height=${height},left=${left},top=${top}`,
  );
}
