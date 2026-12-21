import { Result } from "effect";
import { type KeyboardEvent, type ReactNode, useEffect, useId, useRef, useState } from "react";
import type { WebClient } from "../client/index";
import { Library, type MediaItem, type SearchGroup } from "../client/library";
import { Img, PlayerIcon } from "../components/ui";
import type { Catalog } from "./Home";
import { Palette, type PaletteAction, type PaletteRow } from "./palette";
import { describe, runResult } from "./run";

/** Typing pause before a query is sent, so each keystroke does not hit the server. */
const debounceMs = 150;

const mac = typeof navigator !== "undefined" && /Mac|iPhone|iPad|iPod/.test(navigator.userAgent);
/** The palette chord as this platform spells it. */
export const paletteKeys: readonly string[] = mac ? ["⌘", "K"] : ["Ctrl", "K"];

type Results =
  | { readonly kind: "Idle" }
  | { readonly kind: "Searching"; readonly query: string }
  | { readonly kind: "Failed"; readonly query: string; readonly message: string }
  | { readonly kind: "Found"; readonly query: string; readonly groups: readonly SearchGroup[] };

export function Keys(props: { readonly keys: readonly string[] }) {
  return (
    <span className="web-keys">
      {props.keys.map((key) => (
        <kbd key={key} className="web-kbd">
          {key}
        </kbd>
      ))}
    </span>
  );
}

/**
 * Keyboard-summoned modal on the native `<dialog>`. It appears and disappears instantly: it is
 * opened by a shortcut many times a day, and any animation there reads as lag.
 */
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
      className="web-palette"
      aria-label={props.label}
      onCancel={(event) => {
        event.preventDefault();
        props.onClose();
      }}
      // Escape closes this dialog only, never the player or sheet underneath it.
      onKeyDown={(event) => {
        if (event.key === "Escape") event.stopPropagation();
      }}
      onClick={(event) => {
        if (event.target === event.currentTarget) props.onClose();
      }}
    >
      <div className="web-palette__panel">{props.children}</div>
    </dialog>
  );
}

function subtitle(item: MediaItem) {
  const parts = [
    item.grandparentTitle ?? item.parentTitle,
    item.type === "episode" ? Library.episodeCode(item) : undefined,
    item.year === undefined ? undefined : String(item.year),
  ];
  return parts.filter((p) => p !== undefined).join(" · ");
}

function Row(props: {
  readonly row: PaletteRow;
  readonly active: boolean;
  readonly catalog: Catalog;
  readonly onHover: () => void;
  readonly onRun: () => void;
}) {
  const { row } = props;
  return (
    <li
      id={row.id}
      role="option"
      aria-selected={props.active}
      className="web-palette__row"
      onPointerMove={props.onHover}
      // Keep focus in the input so typing continues after a click.
      onMouseDown={(event) => event.preventDefault()}
      onClick={props.onRun}
    >
      {row.kind === "Action" ? (
        <>
          <span className="web-palette__glyph" aria-hidden="true">
            <PlayerIcon name={row.action.icon} small />
          </span>
          <span className="web-palette__label">{row.action.label}</span>
          {row.action.keys ? <Keys keys={row.action.keys} /> : null}
        </>
      ) : (
        <>
          <span className="web-palette__thumb" aria-hidden="true">
            {row.item.thumb ? (
              <Img
                src={Library.imageUrl(props.catalog.server, row.item.thumb, 96, 144)}
                alt=""
                loading="lazy"
                decoding="async"
              />
            ) : null}
          </span>
          <span className="web-palette__label">
            {row.item.title}
            {subtitle(row.item) ? (
              <span className="web-palette__meta">{subtitle(row.item)}</span>
            ) : null}
          </span>
        </>
      )}
    </li>
  );
}

/**
 * Raycast-style command palette (`⌘K` / `Ctrl K` / `/`): jump anywhere or run an action with the
 * query empty, and search the server as you type. Arrow keys move, Enter runs, Escape closes.
 */
export function CommandPalette(props: {
  readonly client: WebClient;
  readonly catalog: Catalog;
  readonly actions: readonly PaletteAction[];
  readonly onSelectItem: (item: MediaItem) => void;
  readonly onClose: () => void;
}) {
  const { client, catalog } = props;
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
      runResult(client.search(catalog.server, query)).then((result) => {
        if (cancelled) return;
        setResults(
          Result.isSuccess(result)
            ? { kind: "Found", query, groups: result.success }
            : { kind: "Failed", query, message: describe(result.failure) },
        );
      });
    }, debounceMs);
    return () => {
      cancelled = true;
      clearTimeout(timer);
    };
  }, [client, catalog.server, text]);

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
    else props.onSelectItem(row.item);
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
    <KeyDialog label="Command palette" onClose={props.onClose}>
      <div className="web-palette__field">
        <PlayerIcon name="search" small />
        <input
          className="web-palette__input"
          type="text"
          role="combobox"
          aria-expanded="true"
          aria-controls={listId}
          aria-autocomplete="list"
          aria-activedescendant={current?.id}
          aria-label="Search or jump to"
          placeholder={`Search ${catalog.server.name} or jump to…`}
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
        <Keys keys={["Esc"]} />
      </div>
      <div className="web-palette__results" role="listbox" id={listId} aria-label="Results">
        {sections.map((section) => (
          <ul
            key={section.title}
            role="group"
            aria-label={section.title}
            className="web-palette__group"
          >
            <li role="presentation" className="web-palette__heading">
              {section.title}
            </li>
            {section.rows.map((row) => (
              <Row
                key={row.id}
                row={row}
                active={row.id === current?.id}
                catalog={catalog}
                onHover={() => setActive(position.get(row.id) ?? 0)}
                onRun={() => run(row)}
              />
            ))}
          </ul>
        ))}
      </div>
      <footer className="web-palette__status">
        {results.kind === "Searching" ? (
          <span role="status">Searching {catalog.server.name}…</span>
        ) : results.kind === "Failed" ? (
          <span role="alert">{results.message}</span>
        ) : results.kind === "Found" && rows.length === 0 ? (
          <span role="status">
            Nothing on {catalog.server.name} matches “{results.query}”.
          </span>
        ) : (
          <span className="web-palette__hints">
            <Keys keys={["↑", "↓"]} /> to move <Keys keys={["↵"]} /> to open
          </span>
        )}
      </footer>
    </KeyDialog>
  );
}

const shortcuts: readonly {
  readonly title: string;
  readonly rows: readonly { readonly keys: readonly string[]; readonly label: string }[];
}[] = [
  {
    title: "Anywhere",
    rows: [
      { keys: paletteKeys, label: "Command palette" },
      { keys: ["/"], label: "Search" },
      { keys: ["?"], label: "Keyboard shortcuts" },
      { keys: ["Esc"], label: "Close the open panel or player" },
    ],
  },
  {
    title: "Playback",
    rows: [
      { keys: ["Space"], label: "Play or pause" },
      { keys: ["←", "→"], label: "Back or forward 10 seconds" },
      { keys: ["F"], label: "Fullscreen" },
      { keys: ["M"], label: "Mute" },
      { keys: ["C"], label: "Subtitles on or off" },
    ],
  },
];

/** The `?` sheet: every key the app answers to, grouped by where it works. */
export function ShortcutsDialog(props: { readonly onClose: () => void }) {
  return (
    <KeyDialog label="Keyboard shortcuts" onClose={props.onClose}>
      <header className="web-palette__header">
        <h2 className="web-palette__title">Keyboard shortcuts</h2>
        <Keys keys={["Esc"]} />
      </header>
      <div className="web-shortcuts">
        {shortcuts.map((group) => (
          <section key={group.title} className="web-shortcuts__group">
            <h3 className="web-palette__heading">{group.title}</h3>
            <dl className="web-shortcuts__list">
              {group.rows.map((row) => (
                <div key={row.label} className="web-shortcuts__row">
                  <dt>{row.label}</dt>
                  <dd>
                    <Keys keys={row.keys} />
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
