import { Result } from "effect";

/**
 * Plex keys (metadata, part, room source keys) must be server-relative paths. Authenticated
 * URLs are only ever built by resolving such a path against the verified server origin, so a
 * hostile key (absolute URL, `//host` reference, backslash trick) can never redirect a token.
 */
export const ServerPath = {
  resolve: (base: string, path: string): Result.Result<URL, string> => {
    if (!path.startsWith("/") || path.startsWith("//") || path.includes("\\"))
      return Result.fail(`"${path}" is not a server-relative path`);
    const origin = new URL(base).origin;
    const url = new URL(path, origin);
    return url.origin === origin
      ? Result.succeed(url)
      : Result.fail(`"${path}" resolves outside ${origin}`);
  },
} as const;
