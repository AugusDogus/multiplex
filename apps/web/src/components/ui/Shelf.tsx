import {
  createContext,
  type KeyboardEvent,
  type ReactNode,
  useContext,
  useRef,
  useState,
} from "react";
import { FocusMemory, ShelfNav } from "./focus";

const MemoryContext = createContext<FocusMemory>(FocusMemory.create());

/** Scope focus memory, for example per screen. Shelves share a default memory otherwise. */
export const ShelfFocusProvider = MemoryContext.Provider;

/** What a shelf hands each tile so roving focus works. Spread onto `Tile`. */
export type ShelfTileNav = {
  readonly index: number;
  readonly tabIndex: number;
  readonly onFocus: () => void;
};

export type ShelfProps<T> = {
  readonly id: string;
  readonly title: string;
  /** Quiet context under the title, for example which server the row comes from. */
  readonly subtitle?: string;
  readonly items: readonly T[];
  readonly itemKey: (item: T) => string;
  readonly renderTile: (item: T, nav: ShelfTileNav) => ReactNode;
  /** Opens the full collection: the title becomes a link and the row ends with a "See all" cap. */
  readonly onSeeAll?: () => void;
};

function focusTile(root: Element | null, index: number) {
  const tile = root?.querySelector<HTMLElement>(`[data-index="${index}"]`);
  tile?.focus({ preventScroll: true });
  tile?.scrollIntoView({ block: "nearest", inline: "nearest" });
}

/**
 * Horizontal row of tiles with one tab stop. Left/Right/Home/End move within the shelf,
 * Up/Down jump to the neighbouring shelf at the tile last focused there.
 */
export function Shelf<T>(props: ShelfProps<T>) {
  const memory = useContext(MemoryContext);
  const [active, setActive] = useState(() => memory.get(props.id));
  const list = useRef<HTMLDivElement>(null);
  const titleId = `${props.id}-title`;
  const { onSeeAll } = props;
  // The "See all" cap is one more roving stop after the last tile.
  const length = props.items.length + (onSeeAll ? 1 : 0);
  const stop = Math.min(active, length - 1);
  const nav = (index: number) => ({
    index,
    tabIndex: index === stop ? 0 : -1,
    onFocus: () => {
      memory.set(props.id, index);
      setActive(index);
    },
  });

  function onKeyDown(event: KeyboardEvent<HTMLDivElement>) {
    if (!ShelfNav.isNavKey(event.key)) return;
    const next = ShelfNav.within(active, event.key, length);
    if (next !== undefined) {
      event.preventDefault();
      focusTile(list.current, next);
      return;
    }
    const shelves = Array.from(document.querySelectorAll<HTMLElement>("[data-mpx-shelf]"));
    const target = ShelfNav.across(
      shelves.map((s) => s.dataset.mpxShelf ?? ""),
      props.id,
      event.key,
    );
    if (target === undefined) return;
    event.preventDefault();
    focusTile(shelves.find((s) => s.dataset.mpxShelf === target) ?? null, memory.get(target));
  }

  return (
    <section className="mpx-shelf" data-mpx-shelf={props.id} aria-labelledby={titleId}>
      <header className="mpx-shelf__header">
        <h2 className="mpx-shelf__title" id={titleId}>
          {onSeeAll ? (
            <button type="button" className="mpx-shelf__link" onClick={onSeeAll}>
              {props.title}
              <span aria-hidden="true"> ›</span>
            </button>
          ) : (
            props.title
          )}
        </h2>
        {props.subtitle ? <p className="mpx-shelf__subtitle">{props.subtitle}</p> : null}
      </header>
      <div className="mpx-shelf__row" ref={list} role="list" onKeyDown={onKeyDown}>
        {props.items.map((item, index) => (
          <div role="listitem" key={props.itemKey(item)}>
            {props.renderTile(item, nav(index))}
          </div>
        ))}
        {onSeeAll ? (
          <div role="listitem">
            <button
              type="button"
              className="mpx-shelf__more"
              data-index={props.items.length}
              tabIndex={nav(props.items.length).tabIndex}
              onFocus={nav(props.items.length).onFocus}
              onClick={onSeeAll}
            >
              See all
            </button>
          </div>
        ) : null}
      </div>
    </section>
  );
}
