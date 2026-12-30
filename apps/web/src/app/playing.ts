/** Starting something in the player: a title, or a channel. */
import { Effect, Result } from "effect";
import type { Channel, MediaItem } from "../client/library";
import type { Quality } from "../client/playback";
import { Problem } from "../client/problem";
import type { Ready } from "./catalogCache";
import type { ItemPages } from "./items";
import { release } from "./liveChannel";
import type { Navigation } from "./navigation";
import type { Page } from "./page";
import { preloadEngine } from "./preloadEngine";
import { runResult } from "./run";
import type { Notices } from "./useNotice";
import { prepare, prepareLive } from "./Watch";

export function playing(
  { client, catalog }: Ready,
  page: Page,
  nav: Navigation,
  items: ItemPages,
  notices: Notices,
) {
  const { server } = catalog;

  /**
   * Resolves to why the item could not start, if it could not. `leaving` runs only once it can,
   * right before the page changes.
   */
  async function start(
    item: MediaItem,
    mode: "push" | "replace",
    leaving = () => {},
    quality?: Quality,
  ) {
    items.remember(item);
    const turn = page.begin();
    page.setStatus(`Starting ${item.title}`);
    const result = await runResult(prepare(client, server, item, { quality }));
    if (turn.isOver()) return undefined;
    page.setStatus(null);
    if (Result.isFailure(result))
      return Problem.of(result.failure, { before: `${item.title} could not start.` });
    notices.settle("Play");
    leaving();
    nav.go(page.view, { kind: "Playing", planned: result.success }, mode);
    return undefined;
  }

  return {
    play: async (item: MediaItem) => {
      const failure = await start(item, "push");
      if (failure !== undefined) notices.say("Play", failure);
    },

    /** Plays `item` in place of what is playing; see `start`. */
    playNext: (item: MediaItem, leaving: () => void, quality: Quality | undefined) =>
      start(item, "replace", leaving, quality),

    tune: async (channel: Channel) => {
      const turn = page.begin();
      // A tuner can take over ten seconds to deliver.
      page.setStatus(`Tuning ${channel.title}`);
      preloadEngine("channel");
      const result = await runResult(
        client
          .liveStream(server, channel)
          .pipe(Effect.flatMap((stream) => prepareLive(client, server, channel, stream))),
      );
      if (turn.isOver()) {
        // Something else was opened meanwhile, so nobody is left to watch this.
        const tuned = Result.isSuccess(result) ? result.success.live?.tuned : undefined;
        if (tuned !== undefined) release(client, server, tuned);
        return;
      }
      page.setStatus(null);
      if (Result.isFailure(result))
        return notices.say(
          "Play",
          Problem.of(result.failure, { before: `${channel.title} could not start.` }),
        );
      notices.settle("Play");
      nav.go(page.view, { kind: "Playing", planned: result.success });
    },
  };
}
