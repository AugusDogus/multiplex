import type { WatchlistEntry } from "../client/watchlist";
import { type WatchlistState, WatchlistTile } from "./Home";
import { GridSkelly } from "./Loading";
import { gridClass } from "./gridClass";

export function WatchlistGrid(props: {
  readonly watchlist: WatchlistState;
  readonly onSelect: (entry: WatchlistEntry) => void;
}) {
  const { watchlist } = props;
  if (watchlist.kind === "Unknown")
    return <GridSkelly name="multiplex-watchlist" shape="poster" label="Loading your watchlist" />;
  if (watchlist.entries.length === 0)
    return (
      <p className="text-muted-foreground text-sm">
        Your Plex watchlist is empty. Add movies and shows to it from their menu.
      </p>
    );
  return (
    <ul className={gridClass} aria-label="Watchlist items">
      {watchlist.entries.map((entry) => (
        <li key={entry.ratingKey}>
          <WatchlistTile entry={entry} onSelect={props.onSelect} />
        </li>
      ))}
    </ul>
  );
}
