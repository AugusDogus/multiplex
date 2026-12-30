import { Result } from "effect";
import {
  ArrowDown,
  ArrowUp,
  Bookmark,
  Check,
  Home,
  type LucideIcon,
  Monitor,
  Moon,
  Search,
  Settings,
  Sun,
  X,
} from "lucide-react";
import { type KeyboardEvent, type ReactNode, useEffect, useId, useRef, useState } from "react";
import type { VerifiedServer } from "../client/discovery";
import { Facts } from "../client/facts";
import { Format } from "../client/format";
import type { WebClient } from "../client/index";
import { Library, type MediaItem } from "../client/library";
import { Button } from "../components/ui/button";
import { cn } from "../lib/utils";
import { itemPosterThumb } from "./itemPictures";
import { Spinner } from "./Loading";
import { PersonFace } from "./PersonPage";
import {
  type Found,
  type FoundGroup,
  Palette,
  type PaletteAction,
  type PaletteRow,
} from "./palette";
import { runResult } from "./run";
import { Problem } from "../client/problem";
import { ProblemText } from "../components/ui/problem";
import { ServerImages, useServerImage } from "./serverImages";

const debounceMs = 150;

const mac = typeof navigator !== "undefined" && /Mac|iPhone|iPad|iPod/.test(navigator.userAgent);
const paletteKeys: readonly string[] = mac ? ["⌘", "K"] : ["Ctrl", "K"];

type Results =
  | { readonly kind: "Idle" }
  | { readonly kind: "Searching"; readonly query: string }
  | { readonly kind: "Failed"; readonly query: string; readonly problem: Problem }
  | {
      readonly kind: "Found";
      readonly query: string;
      readonly groups: readonly FoundGroup[];
      /** Servers that could not be searched, so missing results are not a mystery. */
      readonly failed: readonly string[];
    };

function Keys(props: { readonly keys: readonly string[] }) {
  return (
    <span className="inline-flex items-center gap-1">
      {props.keys.map((key) => (
        <kbd
          key={key}
          className="bg-muted text-muted-foreground rounded border px-1.5 py-0.5 font-mono text-[11px]"
        >
          {key}
        </kbd>
      ))}
    </span>
  );
}

function KeyDialog(props: {
  readonly label: string;
  readonly onClose: () => void;
  readonly children: ReactNode;
}) {
  const dialog = useRef<HTMLDialogElement>(null);
  useEffect(() => {
    const el = dialog.current;
    if (el && !el.open) el.showModal();
    return () => {
      if (el?.open) el.close();
    };
  }, []);
  return (
    <dialog
      ref={dialog}
      aria-label={props.label}
      onCancel={(event) => {
        event.preventDefault();
        props.onClose();
      }}
      onKeyDown={(event) => {
        if (event.key === "Escape") event.stopPropagation();
      }}
      onClick={(event) => {
        if (event.target === event.currentTarget) props.onClose();
      }}
      className="fixed inset-0 mx-auto mt-[10vh] mb-auto max-h-[82vh] w-[min(600px,calc(100vw-2rem))] overflow-hidden rounded-2xl border bg-transparent p-0 text-foreground backdrop:bg-black/50 backdrop:backdrop-blur-xs"
    >
      <div className="glass-panel flex max-h-[82vh] flex-col overflow-hidden rounded-2xl border bg-(--glass-popover) shadow-dialog">
        {props.children}
      </div>
    </dialog>
  );
}

const actionIcons: Record<PaletteAction["icon"], LucideIcon> = {
  home: Home,
  watchlist: Bookmark,
  settings: Settings,
  light: Sun,
  dark: Moon,
  system: Monitor,
};

/** `The Show · S1 · E2 · 2024 · Episode`, `2 items · Collection` */
export const subtitle = (item: MediaItem) =>
  [
    item.type === "collection" && item.childCount !== undefined
      ? Format.itemCount(item.childCount)
      : undefined,
    item.type === "episode" ? item.grandparentTitle : item.parentTitle,
    Library.episodeCode(item),
    item.year === undefined ? undefined : String(item.year),
    Facts.typeLabel(item.type),
  ]
    .filter((part) => part !== undefined)
    .join(" · ");

function RowThumb(props: { readonly thumb: string | undefined }) {
  const src = useServerImage(props.thumb);
  const [failedSrc, setFailedSrc] = useState<string | undefined>(undefined);
  return src && src !== failedSrc ? (
    <img
      src={src}
      alt=""
      className="bg-muted h-10 w-7 shrink-0 rounded object-cover"
      onError={() => setFailedSrc(src)}
    />
  ) : (
    <div className="bg-muted h-10 w-7 shrink-0 rounded" aria-hidden="true" />
  );
}

const RowText = (props: { readonly title: string; readonly detail: string }) => (
  <div className="min-w-0 flex-1">
    <p className="truncate font-medium">{props.title}</p>
    <p className="text-muted-foreground truncate text-xs">{props.detail}</p>
  </div>
);

function Row(props: {
  readonly client: WebClient;
  readonly row: PaletteRow;
  readonly active: boolean;
  readonly onHover: () => void;
  readonly onRun: () => void;
}) {
  const { row, active } = props;
  const Icon = row.kind === "Action" ? actionIcons[row.action.icon] : undefined;
  return (
    <li
      id={row.id}
      role="option"
      aria-selected={active}
      onMouseEnter={props.onHover}
      onClick={props.onRun}
      className={cn(
        "flex cursor-pointer items-center justify-between gap-3 rounded-lg px-3 py-2 text-sm transition-colors",
        active ? "bg-accent text-accent-foreground" : "text-foreground hover:bg-accent/60",
      )}
    >
      {row.kind === "Action" ? (
        <>
          {Icon ? <Icon className="text-icon-muted size-4 shrink-0" aria-hidden="true" /> : null}
          <span className="flex-1 truncate font-medium">{row.action.label}</span>
          {row.action.current ? (
            <Check className="text-icon-muted size-4 shrink-0" aria-label="In use" />
          ) : null}
        </>
      ) : (
        <ServerImages client={props.client} server={row.found.server}>
          <div className="flex w-full min-w-0 items-center gap-3">
            {"item" in row.found ? (
              <>
                <RowThumb thumb={itemPosterThumb(row.found.item)} />
                <RowText title={row.found.item.title} detail={subtitle(row.found.item)} />
              </>
            ) : (
              <>
                <PersonFace
                  name={row.found.person.name}
                  picture={row.found.person.picture}
                  className="size-10 shrink-0 [&_[data-slot=avatar-fallback]]:text-xs"
                />
                <RowText
                  title={row.found.person.name}
                  detail={row.found.person.libraries.join(" · ")}
                />
              </>
            )}
            <span className="text-muted-foreground max-w-32 truncate text-xs">
              {row.found.server.name}
            </span>
          </div>
        </ServerImages>
      )}
    </li>
  );
}

/** How the search goes, in the middle where its results will stand. */
export function SearchNews(props: {
  readonly results: Results;
  readonly query: string;
  /** Whether nothing at all is listed, not even an action. */
  readonly isEmpty: boolean;
}) {
  const { results, query } = props;
  const box = "text-muted-foreground shrink-0 px-4 py-5 text-center text-sm";
  if (query === "") return null;
  // Typing goes on before the next search is sent.
  if (results.kind === "Idle" || results.kind === "Searching" || results.query !== query)
    return (
      <div className={cn(box, "flex items-center justify-center gap-2")}>
        <Spinner label="Searching your servers" />
        <span aria-hidden="true">Searching</span>
      </div>
    );
  if (results.kind === "Failed")
    return (
      <ProblemText
        problem={{ ...results.problem, text: `Could not search. ${results.problem.text}` }}
        className={cn(box, "text-destructive")}
      />
    );
  const missing =
    results.failed.length > 0 ? `Could not search ${results.failed.join(", ")}.` : undefined;
  if (!props.isEmpty && missing === undefined) return null;
  return (
    <p role="status" className={box}>
      {props.isEmpty ? `No results for “${query}”` : null}
      {props.isEmpty && missing !== undefined ? <br /> : null}
      {missing}
    </p>
  );
}

export function CommandPalette(props: {
  readonly client: WebClient;
  /** Every connected server; all of them are searched. */
  readonly servers: readonly VerifiedServer[];
  readonly actions: readonly PaletteAction[];
  readonly onSelect: (found: Found) => void;
  readonly onClose: () => void;
}) {
  const { client, servers } = props;
  const [text, setText] = useState("");
  const [results, setResults] = useState<Results>({ kind: "Idle" });
  const [active, setActive] = useState(0);
  const listId = useId();

  useEffect(() => {
    const query = text.trim();
    if (query.length === 0) {
      setResults({ kind: "Idle" });
      return;
    }
    let cancelled = false;
    const timer = setTimeout(() => {
      setResults({ kind: "Searching", query });
      void Promise.all(
        servers.map(async (server) => ({
          server,
          result: await runResult(client.search(server, query)),
        })),
      ).then((answers) => {
        if (cancelled) return;
        const found = answers.flatMap(({ server, result }) =>
          Result.isSuccess(result) ? [{ server, ...result.success }] : [],
        );
        const failures = answers.flatMap(({ server, result }) =>
          Result.isFailure(result) ? [{ name: server.name, why: Problem.of(result.failure) }] : [],
        );
        const [first] = failures;
        setResults(
          found.length === 0 && first !== undefined
            ? { kind: "Failed", query, problem: first.why }
            : {
                kind: "Found",
                query,
                groups: Palette.merge(found),
                failed: failures.map((failure) => failure.name),
              },
        );
      });
    }, debounceMs);
    return () => {
      cancelled = true;
      clearTimeout(timer);
    };
  }, [client, servers, text]);

  const query = text.trim();
  const found = results.kind === "Found" && results.query === query ? results.groups : [];
  const sections = Palette.sections(props.actions, query, found);
  const rows = sections.flatMap((s) => s.rows);
  const current = rows[Math.min(active, rows.length - 1)];

  useEffect(() => {
    if (current) document.getElementById(current.id)?.scrollIntoView({ block: "nearest" });
  }, [current]);

  function run(row: PaletteRow) {
    if (row.kind === "Action") row.action.run();
    else props.onSelect(row.found);
  }

  function onKeyDown(event: KeyboardEvent<HTMLInputElement>) {
    if (event.key === "ArrowDown" || event.key === "ArrowUp") {
      event.preventDefault();
      setActive((i) =>
        Palette.move(Math.min(i, rows.length - 1), event.key === "ArrowDown" ? 1 : -1, rows.length),
      );
    } else if (event.key === "Enter" && current) {
      event.preventDefault();
      run(current);
    }
  }

  const position = new Map(rows.map((row, i) => [row.id, i]));
  return (
    <KeyDialog label="Search and actions" onClose={props.onClose}>
      <div className="flex items-center gap-2.5 border-b px-4 py-3">
        <Search className="text-muted-foreground size-4 shrink-0" aria-hidden="true" />
        <input
          className="placeholder:text-muted-foreground w-full bg-transparent text-sm outline-none"
          type="text"
          role="combobox"
          aria-expanded="true"
          aria-controls={listId}
          aria-autocomplete="list"
          aria-activedescendant={current?.id}
          aria-label="Search or jump to"
          placeholder="Search"
          value={text}
          autoFocus
          spellCheck={false}
          autoComplete="off"
          onChange={(e) => {
            setText(e.target.value);
            setActive(0);
          }}
          onKeyDown={onKeyDown}
        />
        <span className="max-md:hidden">
          <Keys keys={["Esc"]} />
        </span>
        <Button
          type="button"
          variant="ghost"
          size="icon-sm"
          className="-mr-2 md:hidden"
          aria-label="Close search"
          onClick={props.onClose}
        >
          <X />
        </Button>
      </div>

      <div
        className={cn(
          "flex min-h-0 flex-1 flex-col gap-3 overflow-y-auto p-2",
          rows.length === 0 && "hidden",
        )}
        role="listbox"
        id={listId}
        aria-label="Results"
      >
        {sections.map((section) => (
          <ul
            key={section.title}
            role="group"
            aria-label={section.title}
            className="flex flex-col gap-0.5"
          >
            <li
              role="presentation"
              className="text-muted-foreground px-3 py-1.5 text-xs font-medium"
            >
              {section.title}
            </li>
            {section.rows.map((row) => (
              <Row
                key={row.id}
                client={client}
                row={row}
                active={row.id === current?.id}
                onHover={() => setActive(position.get(row.id) ?? 0)}
                onRun={() => run(row)}
              />
            ))}
          </ul>
        ))}
      </div>

      <SearchNews results={results} query={query} isEmpty={rows.length === 0} />

      {/* A phone has no keys to tell of. */}
      <footer className="text-muted-foreground flex items-center gap-3 border-t px-4 py-2.5 text-xs max-md:hidden">
        <span className="inline-flex items-center gap-1">
          <kbd className="bg-muted rounded border p-0.5">
            <ArrowUp className="size-3" />
          </kbd>
          <kbd className="bg-muted rounded border p-0.5">
            <ArrowDown className="size-3" />
          </kbd>
          Navigate
        </span>
        <span className="inline-flex items-center gap-1">
          <kbd className="bg-muted rounded border px-1 py-0.5 font-mono text-[10px]">Enter</kbd>
          Select
        </span>
      </footer>
    </KeyDialog>
  );
}

const shortcutGroups: readonly {
  readonly title: string;
  readonly items: readonly { readonly keys: readonly string[]; readonly label: string }[];
}[] = [
  {
    title: "Navigation",
    items: [
      { keys: paletteKeys, label: "Open search and command palette" },
      { keys: ["/"], label: "Search" },
      { keys: ["?"], label: "Keyboard shortcuts" },
      { keys: ["Esc"], label: "Close modal or go back" },
    ],
  },
  {
    title: "Playback",
    items: [
      { keys: ["Space", "K"], label: "Play or pause" },
      { keys: ["←", "J"], label: "Seek backward" },
      { keys: ["→", "L"], label: "Seek forward" },
      { keys: ["↑"], label: "Volume up" },
      { keys: ["↓"], label: "Volume down" },
      { keys: ["M"], label: "Mute or unmute" },
      { keys: ["C"], label: "Toggle subtitles" },
      { keys: ["F"], label: "Fullscreen" },
    ],
  },
  {
    title: "Playback outside a room",
    items: [
      { keys: ["Shift ←", "Shift →"], label: "Seek 30 seconds" },
      { keys: [",", "."], label: "Seek 1 second" },
      { keys: ["Home", "End"], label: "Go to the start or end" },
      { keys: ["0–9"], label: "Go to 0% to 90%" },
    ],
  },
];

export function ShortcutsDialog(props: { readonly onClose: () => void }) {
  return (
    <KeyDialog label="Keyboard shortcuts" onClose={props.onClose}>
      <div className="flex items-center justify-between border-b px-5 py-4">
        <h2 className="text-base font-semibold">Keyboard shortcuts</h2>
        <Button type="button" variant="ghost" size="sm" onClick={props.onClose}>
          Close
        </Button>
      </div>
      <div className="flex min-h-0 flex-col gap-5 overflow-y-auto p-5">
        {shortcutGroups.map((group) => (
          <section key={group.title} className="flex flex-col gap-2">
            <h3 className="text-muted-foreground text-xs font-semibold tracking-wider uppercase">
              {group.title}
            </h3>
            <dl className="flex flex-col gap-2">
              {group.items.map((item) => (
                <div key={item.label} className="flex items-center justify-between gap-4 text-sm">
                  <dt>{item.label}</dt>
                  <dd>
                    <Keys keys={item.keys} />
                  </dd>
                </div>
              ))}
            </dl>
          </section>
        ))}
      </div>
    </KeyDialog>
  );
}
