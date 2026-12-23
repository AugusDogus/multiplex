import { Upload } from "lucide-react";
import { type FormEvent, useEffect, useRef, useState } from "react";
import { Button } from "~/components/ui/button";
import {
  Dialog,
  DialogDescription,
  DialogHeader,
  DialogPanel,
  DialogPopup,
  DialogTitle,
} from "~/components/ui/dialog";
import { Input } from "~/components/ui/input";
import { Skeleton } from "~/components/ui/skeleton";
import { type OpenVsxExtension, OpenVsxThemes } from "~/lib/themes/open-vsx-themes";
import { ThemeFiles } from "~/lib/themes/theme-files";
import { ThemePreferences } from "~/lib/themes/theme-preferences";
import { ThemeStore } from "~/lib/themes/theme-store";
import type { VsCodeTheme } from "~/lib/themes/vscode-theme";

type Busy =
  | { readonly kind: "Idle" }
  | { readonly kind: "Reading" }
  | { readonly kind: "Searching" }
  | { readonly kind: "Installing"; readonly id: string };

const idOf = (extension: OpenVsxExtension) => `${extension.namespace}/${extension.name}`;

/** Themes from VS Code files or the Open VSX registry, saved in this browser. */
export function AddThemeDialog(props: { readonly onClose: () => void }) {
  const input = useRef<HTMLInputElement>(null);
  const [busy, setBusy] = useState<Busy>({ kind: "Idle" });
  const [error, setError] = useState<string | null>(null);
  const [query, setQuery] = useState("");
  const [found, setFound] = useState<readonly OpenVsxExtension[] | null>(null);
  const request = useRef<AbortController | null>(null);
  useEffect(() => () => request.current?.abort(), []);
  const idle = busy.kind === "Idle";

  function start(next: Busy) {
    request.current?.abort();
    const controller = new AbortController();
    request.current = controller;
    setBusy(next);
    setError(null);
    return controller.signal;
  }

  /** Saves the themes and closes; a refusal stays open and says why. */
  function finish(result: Awaited<ReturnType<typeof ThemeFiles.read>>, signal: AbortSignal) {
    if (signal.aborted) return;
    setBusy({ kind: "Idle" });
    const themes: readonly VsCodeTheme[] = result.ok ? result.value : [];
    const saved = result.ok
      ? ThemeStore.update((current) => ThemePreferences.installAndSelect(current, themes))
      : result;
    if (saved.ok) props.onClose();
    else setError(saved.error);
  }

  async function importFiles(files: readonly File[]) {
    if (files.length === 0) return;
    const signal = start({ kind: "Reading" });
    finish(await ThemeFiles.read(files), signal);
  }

  async function install(extension: OpenVsxExtension) {
    const signal = start({ kind: "Installing", id: idOf(extension) });
    finish(await OpenVsxThemes.install(extension, signal), signal);
  }

  async function search(event: FormEvent) {
    event.preventDefault();
    if (query.trim() === "") return;
    const signal = start({ kind: "Searching" });
    const result = await OpenVsxThemes.search(query, signal);
    if (signal.aborted) return;
    setBusy({ kind: "Idle" });
    setFound(result.ok ? result.value : null);
    if (!result.ok) setError(result.error);
  }

  return (
    <Dialog
      open
      onOpenChange={(open) => {
        if (!open) props.onClose();
      }}
    >
      <DialogPopup className="sm:max-w-xl">
        <DialogHeader>
          <DialogTitle>Add theme</DialogTitle>
          <DialogDescription>
            Import a VS Code theme or find one on Open VSX. Themes are saved in this browser.
          </DialogDescription>
        </DialogHeader>
        <DialogPanel className="flex flex-col gap-4">
          <input
            ref={input}
            type="file"
            accept=".json,.jsonc,application/json"
            multiple
            className="hidden"
            aria-label="Import VS Code theme files"
            onChange={(event) => {
              const files = Array.from(event.currentTarget.files ?? []);
              event.currentTarget.value = "";
              void importFiles(files);
            }}
          />
          <div className="flex flex-wrap items-center justify-between gap-3 rounded-[10px] border border-dashed p-4">
            <div className="flex flex-col gap-1">
              <p className="text-sm font-medium">Theme files</p>
              <p className="text-muted-foreground text-xs">
                VS Code JSON or JSONC, up to 1 MB each.
              </p>
            </div>
            <Button
              type="button"
              variant="outline"
              size="sm"
              loading={busy.kind === "Reading"}
              disabled={!idle}
              onClick={() => input.current?.click()}
            >
              <Upload className="size-3.5" />
              Import VS Code theme
            </Button>
          </div>

          <div className="flex flex-col gap-3 border-t pt-4">
            <div className="flex flex-col gap-1">
              <h3 className="text-sm font-medium">Community themes</h3>
              <p className="text-muted-foreground text-sm">
                Find VS Code color themes on{" "}
                <a
                  className="underline underline-offset-4"
                  href="https://open-vsx.org"
                  target="_blank"
                  rel="noreferrer"
                >
                  Open VSX
                </a>
                .
              </p>
            </div>
            <form className="flex items-center gap-2" onSubmit={(event) => void search(event)}>
              <Input
                type="search"
                aria-label="Search themes"
                placeholder="Dracula, Nord, Catppuccin"
                value={query}
                onChange={(event) => setQuery(event.target.value)}
                maxLength={200}
              />
              <Button
                type="submit"
                variant="outline"
                loading={busy.kind === "Searching"}
                disabled={!idle || query.trim() === ""}
              >
                Search
              </Button>
            </form>
            {busy.kind === "Searching" ? (
              <div className="flex flex-col gap-2" role="status" aria-label="Searching themes">
                <Skeleton className="h-20" />
                <Skeleton className="h-20" />
              </div>
            ) : found === null ? null : found.length === 0 ? (
              <p className="text-muted-foreground text-sm" role="status">
                No themes found. Try a different search.
              </p>
            ) : (
              <ul className="flex max-h-80 flex-col gap-2 overflow-y-auto">
                {found.map((extension) => {
                  const name = extension.displayName ?? extension.name;
                  return (
                    <li
                      key={idOf(extension)}
                      className="flex items-center gap-3 rounded-[10px] border p-3"
                    >
                      <div className="min-w-0 flex-1">
                        <p className="truncate text-sm font-medium">{name}</p>
                        <p className="text-muted-foreground truncate text-xs">
                          {extension.namespace}
                        </p>
                        {extension.description ? (
                          <p className="text-muted-foreground mt-1 line-clamp-2 text-xs">
                            {extension.description}
                          </p>
                        ) : null}
                      </div>
                      <Button
                        type="button"
                        variant="outline"
                        size="sm"
                        aria-label={`Add ${name}`}
                        loading={busy.kind === "Installing" && busy.id === idOf(extension)}
                        disabled={!idle}
                        onClick={() => void install(extension)}
                      >
                        Add
                      </Button>
                    </li>
                  );
                })}
              </ul>
            )}
          </div>
          {error === null ? null : (
            <p role="alert" className="text-destructive text-sm">
              {error}
            </p>
          )}
        </DialogPanel>
      </DialogPopup>
    </Dialog>
  );
}
