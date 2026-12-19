/**
 * Links into the app from outside, as the companion (`multiplex.gg/r/<id>`) and shared invites
 * produce them: `/?roomId=<id>`, `/r/<id>` or `/watch/<id>`. Room IDs follow the companion's
 * pattern, so nothing else from the URL is ever acted on.
 */
export type DeepLink = { readonly kind: "Room"; readonly roomId: string };

const roomIdPattern = /^[A-Za-z0-9_-]{1,128}$/;
const roomPath = /^\/(?:r|watch)\/([^/]+)\/?$/;

const decoded = (segment: string) => {
  try {
    return decodeURIComponent(segment);
  } catch {
    return undefined;
  }
};

export const DeepLink = {
  isRoomId: (value: string) => roomIdPattern.test(value),

  parse: (href: string): DeepLink | undefined => {
    if (!URL.canParse(href)) return undefined;
    const url = new URL(href);
    const fromPath = roomPath.exec(url.pathname)?.[1];
    const candidate = url.searchParams.get("roomId") ?? (fromPath ? decoded(fromPath) : undefined);
    return candidate !== undefined && candidate !== null && DeepLink.isRoomId(candidate)
      ? { kind: "Room", roomId: candidate }
      : undefined;
  },

  /** The same address with the room link removed, for `history.replaceState` once captured. */
  strip: (href: string): string => {
    if (!URL.canParse(href)) return href;
    const url = new URL(href);
    url.searchParams.delete("roomId");
    if (roomPath.test(url.pathname)) url.pathname = "/";
    return `${url.pathname}${url.search}${url.hash}`;
  },
} as const;
