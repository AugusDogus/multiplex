import { type ThemeResult, VsCodeTheme } from "./vscode-theme";

async function readOne(file: File): Promise<ThemeResult<VsCodeTheme>> {
  if (file.size > VsCodeTheme.maxBytes)
    return { ok: false, error: `${file.name} is larger than 1 MB. Choose a smaller theme file.` };
  const text = await file.text().catch(() => undefined);
  if (text === undefined)
    return {
      ok: false,
      error: `${file.name} could not be read. Select the file again. Your saved themes are unchanged.`,
    };
  const parsed = VsCodeTheme.parse(text, file.name);
  return parsed.ok ? parsed : { ok: false, error: `${file.name}: ${parsed.error}` };
}

export const ThemeFiles = {
  /** Every file or none: one bad theme installs nothing, and says which file it was. */
  read: async (files: readonly File[]): Promise<ThemeResult<readonly VsCodeTheme[]>> => {
    if (files.length > 40) return { ok: false, error: "Import up to 40 theme files at a time." };
    const read = await Promise.all(files.map(readOne));
    const failed = read.find((result) => !result.ok);
    if (failed !== undefined && !failed.ok) return failed;
    return { ok: true, value: read.flatMap((result) => (result.ok ? [result.value] : [])) };
  },
} as const;
