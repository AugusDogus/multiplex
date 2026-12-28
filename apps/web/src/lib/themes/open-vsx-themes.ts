import { Result, Schema as S } from "effect";
import type { ThemeResult, VsCodeTheme } from "./vscode-theme";

type ThemeFetch = (url: string, init: RequestInit) => Promise<Response>;

const origin = "https://open-vsx.org";
const maxSearchBytes = 512 * 1024;

/** Downloads only ever come from Open VSX itself. */
const isDownload = (value: string) => {
  if (!URL.canParse(value)) return false;
  const url = new URL(value);
  return (
    url.origin === origin &&
    url.pathname.startsWith("/api/") &&
    url.username === "" &&
    url.password === ""
  );
};

const Extension = S.Struct({
  namespace: S.String.check(S.isMinLength(1), S.isMaxLength(100)),
  name: S.String.check(S.isMinLength(1), S.isMaxLength(100)),
  displayName: S.optionalKey(S.String.check(S.isMaxLength(200))),
  description: S.optionalKey(S.String.check(S.isMaxLength(2000))),
  files: S.Struct({ download: S.String }),
});
export type OpenVsxExtension = typeof Extension.Type;

const decodeSearch = S.decodeUnknownResult(
  S.fromJsonString(S.Struct({ extensions: S.Array(Extension).check(S.isMaxLength(12)) })),
);

const refused = (error: string) => ({ ok: false, error }) as const;

/** Reads at most `limit` bytes, so an endless answer cannot fill memory. */
async function request(
  url: string,
  limit: number,
  signal: AbortSignal,
  fetchResponse: ThemeFetch,
): Promise<ThemeResult<Uint8Array>> {
  try {
    const response = await fetchResponse(url, {
      signal: AbortSignal.any([signal, AbortSignal.timeout(20_000)]),
      credentials: "omit",
      referrerPolicy: "no-referrer",
    });
    if (!response.ok || response.body === null)
      return refused(
        "Open VSX has a problem right now. Try again in a moment. Your saved themes are unchanged.",
      );
    const reader = response.body.getReader();
    const chunks: Uint8Array<ArrayBuffer>[] = [];
    let size = 0;
    try {
      for (;;) {
        const next = await reader.read();
        if (next.done) break;
        size += next.value.byteLength;
        if (size > limit)
          return refused(
            "The Open VSX response exceeds the import size limit. Try a smaller extension or import a theme JSON file.",
          );
        chunks.push(next.value);
      }
    } finally {
      await reader.cancel();
    }
    return { ok: true, value: new Uint8Array(await new Blob(chunks).arrayBuffer()) };
  } catch {
    return refused(
      signal.aborted
        ? "The theme request was cancelled."
        : "Open VSX could not be reached. Check your connection and try again. Your saved themes are unchanged.",
    );
  }
}

/** Community VS Code color themes from the Open VSX registry. */
export const OpenVsxThemes = {
  search: async (
    query: string,
    signal: AbortSignal,
    fetchResponse: ThemeFetch = fetch,
  ): Promise<ThemeResult<readonly OpenVsxExtension[]>> => {
    const params = new URLSearchParams({
      query: query.trim(),
      category: "Themes",
      size: "12",
      sortBy: "relevance",
    });
    const response = await request(
      `${origin}/api/-/search?${params}`,
      maxSearchBytes,
      signal,
      fetchResponse,
    );
    if (!response.ok) return response;
    const decoded = decodeSearch(new TextDecoder().decode(response.value));
    return Result.isSuccess(decoded) &&
      decoded.success.extensions.every((extension) => isDownload(extension.files.download))
      ? { ok: true, value: decoded.success.extensions }
      : refused("Open VSX returned an unreadable search result. Try again shortly.");
  },

  install: async (
    extension: OpenVsxExtension,
    signal: AbortSignal,
    fetchResponse: ThemeFetch = fetch,
  ): Promise<ThemeResult<readonly VsCodeTheme[]>> => {
    if (!isDownload(extension.files.download))
      return refused("This extension has an invalid download address. Search again and retry.");
    // The unzipper is only needed here.
    const importer = await import("./theme-extension").catch(() => undefined);
    if (importer === undefined)
      return refused(
        "The theme importer could not load. Check your connection and reload Multiplex. Your saved themes are unchanged.",
      );
    const { ThemeExtension } = importer;
    const response = await request(
      extension.files.download,
      ThemeExtension.maxBytes,
      signal,
      fetchResponse,
    );
    return response.ok ? ThemeExtension.read(response.value) : response;
  },
} as const;
