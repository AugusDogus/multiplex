/**
 * The PIN that a trip to Plex's sign-in page was made with, for the page it comes back to. Without
 * Effect: the front door has this before there is an app.
 */
export type PendingAuth = { readonly id: number; readonly code: string };

const key = "mpx.pendingAuth";

function parse(value: unknown): PendingAuth | undefined {
  if (typeof value !== "object" || value === null) return undefined;
  const id = "id" in value ? value.id : undefined;
  const code = "code" in value ? value.code : undefined;
  return typeof id === "number" && Number.isInteger(id) && typeof code === "string"
    ? { id, code }
    : undefined;
}

export const PendingAuth = {
  parse,

  saved: (): PendingAuth | undefined => {
    try {
      const raw = sessionStorage.getItem(key);
      return raw === null ? undefined : parse(JSON.parse(raw));
    } catch {
      return undefined;
    }
  },

  /** Whether the browser kept it. */
  save: ({ id, code }: PendingAuth): boolean => {
    try {
      sessionStorage.setItem(key, JSON.stringify({ id, code }));
      return true;
    } catch {
      return false;
    }
  },

  clear: () => {
    try {
      sessionStorage.removeItem(key);
    } catch {
      // Then nothing was kept either.
    }
  },
} as const;
