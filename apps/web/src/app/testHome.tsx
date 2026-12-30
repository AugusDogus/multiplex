/** Home's Continue Watching for tests that draw Home by itself, with cards that do nothing. */
import { fromPartial } from "@total-typescript/shoehorn";
import { Begun } from "./begun";
import { BegunRow, type Catalog } from "./Home";
import { makePageCaches } from "./pageCache";

const noop = () => {};

export const begunOf = ({ server, continueWatching: items }: Catalog) =>
  items.length === 0 ? null : (
    <BegunRow
      row={Begun.byTime([{ server, items }])}
      isComing={false}
      server={server}
      onTouch={noop}
      of={{
        client: fromPartial({}),
        caches: makePageCaches(),
        cardsOf: () => ({
          onSelect: noop,
          onPlay: noop,
          onRestart: noop,
          onWatchTogether: noop,
          onRemoveFromContinueWatching: noop,
          onSetWatched: noop,
          onToggleWatchlist: noop,
          onAddToPlaylist: noop,
          onGetInfo: noop,
          onQueue: noop,
        }),
        isOnWatchlist: () => undefined,
        canQueueOn: () => () => false,
      }}
    />
  );
