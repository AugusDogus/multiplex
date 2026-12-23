import { Result, Schema as S } from "effect";
import { unzipSync } from "fflate";
import { type ThemeResult, VsCodeTheme } from "./vscode-theme";

const maxJsonBytes = 1024 * 1024;
const manifestPath = "extension/package.json";

const decodeThemeFile = S.decodeUnknownResult(
  S.Struct({
    include: S.optional(S.String),
    colors: S.optional(S.Record(S.String, S.String)),
  }),
);
const decodeManifest = S.decodeUnknownResult(
  S.Struct({
    contributes: S.Struct({
      themes: S.Array(
        S.Struct({
          label: S.optional(S.String),
          path: S.String,
          uiTheme: S.Literals(["vs", "vs-dark", "hc-black", "hc-light"]),
        }),
      ).check(S.isMinLength(1), S.isMaxLength(40)),
    }),
  }),
);

const refused = (error: string) => ({ ok: false, error }) as const;

function decode<A, E>(
  source: Uint8Array,
  decoder: (value: unknown) => Result.Result<A, E>,
): ThemeResult<A> {
  const json = VsCodeTheme.jsonc(new TextDecoder().decode(source));
  const decoded = json.ok ? decoder(json.value) : undefined;
  return decoded !== undefined && Result.isSuccess(decoded)
    ? { ok: true, value: decoded.success }
    : refused(
        "A theme file has invalid JSON or an unsupported format. No themes were installed. Try another extension.",
      );
}

/** A path inside the archive. Includes are only ever looked up there, never fetched. */
function resolvePath(path: string, from = manifestPath): ThemeResult<string> {
  if (path.length > 1024 || /[\0:\\]/.test(path) || path.startsWith("/"))
    return refused("The theme contains an invalid file path. Choose another extension.");
  const segments = from.split("/").slice(0, -1);
  for (const part of path.split("/")) {
    if (part === "." || part === "") continue;
    if (part !== "..") segments.push(part);
    else if (segments.length <= 1)
      return refused("A theme include points outside its extension. Choose another extension.");
    else segments.pop();
  }
  return { ok: true, value: segments.join("/") };
}

/** The archive's JSON files; everything else in it, code included, is never unpacked. */
function extract(bytes: Uint8Array): ThemeResult<ReadonlyMap<string, Uint8Array>> {
  if (bytes.byteLength > ThemeExtension.maxBytes)
    return refused("This extension is larger than 20 MB. Choose a smaller theme extension.");
  let entries = 0;
  let expanded = 0;
  let oversized = false;
  try {
    const files = unzipSync(bytes, {
      filter: (entry) => {
        entries += 1;
        if (entries > 2000) oversized = true;
        if (!entry.name.startsWith("extension/") || !/\.jsonc?$/i.test(entry.name)) return false;
        expanded += entry.originalSize;
        if (entry.originalSize > maxJsonBytes || expanded > 8 * maxJsonBytes) oversized = true;
        return !oversized;
      },
    });
    return oversized
      ? refused(
          "The extension exceeds the theme import limits. Choose a smaller extension. Existing themes are unchanged.",
        )
      : { ok: true, value: new Map(Object.entries(files)) };
  } catch {
    // fflate throws on a corrupt archive.
    return refused(
      "The extension archive could not be read. Try another extension. Existing themes are unchanged.",
    );
  }
}

function resolveColors(
  files: ReadonlyMap<string, Uint8Array>,
  path: string,
  chain: readonly string[] = [],
): ThemeResult<Readonly<Record<string, string>>> {
  if (chain.includes(path) || chain.length >= 8)
    return refused(
      "The theme has circular or excessively nested includes. Choose another extension.",
    );
  const source = files.get(path);
  if (source === undefined)
    return refused(`The extension is missing ${path}. Choose another extension.`);
  const theme = decode(source, decodeThemeFile);
  if (!theme.ok) return theme;
  const colors = theme.value.colors ?? {};
  if (theme.value.include === undefined) return { ok: true, value: colors };
  const parent = resolvePath(theme.value.include, path);
  if (!parent.ok) return parent;
  const inherited = resolveColors(files, parent.value, [...chain, path]);
  return inherited.ok ? { ok: true, value: { ...inherited.value, ...colors } } : inherited;
}

/** The color themes of a VS Code extension archive (`.vsix`). None of its code runs. */
export const ThemeExtension = {
  maxBytes: 20 * 1024 * 1024,

  read: (bytes: Uint8Array): ThemeResult<readonly VsCodeTheme[]> => {
    const files = extract(bytes);
    if (!files.ok) return files;
    const source = files.value.get(manifestPath);
    if (source === undefined)
      return refused("The extension is missing its manifest. Choose another theme extension.");
    const manifest = decode(source, decodeManifest);
    if (!manifest.ok) return manifest;
    const themes: VsCodeTheme[] = [];
    for (const { label, path: declared, uiTheme } of manifest.value.contributes.themes) {
      const path = resolvePath(declared);
      if (!path.ok) return path;
      const colors = resolveColors(files.value, path.value);
      if (!colors.ok) return colors;
      const theme = VsCodeTheme.fromObject(
        {
          name: label,
          type: uiTheme === "vs" ? "light" : uiTheme === "vs-dark" ? "dark" : uiTheme,
          colors: colors.value,
        },
        path.value.split("/").at(-1),
      );
      if (!theme.ok) return theme;
      themes.push(theme.value);
    }
    return { ok: true, value: themes };
  },
} as const;
