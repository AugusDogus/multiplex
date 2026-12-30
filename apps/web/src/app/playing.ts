/** Starting something in the player: a title, or a channel. */
import { Effect, Result } from "effect";
import type { VerifiedServer } from "../client/discovery";
import type { Channel, MediaItem } from "../client/library";
import type { Quality } from "../client/playback";
import { type Described, Problem } from "../client/problem";
import type { Ready } from "./catalogCache";
import type { ItemPages } from "./items";
import { release } from "./liveChannel";
import type { Navigation } from "./navigation";
import type { Page, PlayerStage, View } from "./page";
import { preloadEngine } from "./preloadEngine";
import { runResult } from "./run";
import { type Planned, prepare, prepareLive } from "./Watch";

/** Where the player opens: over which page, and for a title of which server. */
type Place = { readonly view?: View; readonly server?: VerifiedServer };

/** A title as if it had never been begun. */
const anew = (item: MediaItem): MediaItem => ({ ...item, viewOffset: 0 });

export function playing({ client, catalog }: Ready, page: Page, nav: Navigation, items: ItemPages) {
  const { server: here } = catalog;

  /** Ends a stream that nobody will see. */
  function discard(server: VerifiedServer, { intent, live }: Planned) {
    // The server ends an idle one by itself, so a failure here is nothing to tell.
    if (intent.kind === "Hls" && intent.session !== undefined)
      void client.stopTranscode(server, intent.session);
    if (live?.tuned !== undefined) release(client, server, live.tuned);
  }

  /**
   * Opens the player at once, and the stream in it when the server has it. `none` leaves the
   * address as it is.
   */
  async function open(
    what: Pick<PlayerStage, "item" | "channel">,
    load: Effect.Effect<Planned, Described>,
    mode: "push" | "replace" | "none",
    { view = page.view, server = here }: Place = {},
  ) {
    const show = (stream: PlayerStage["stream"]): PlayerStage => ({
      kind: "Playing",
      ...what,
      stream,
    });
    const attempt = async () => {
      const turn = page.begin();
      const result = await runResult(load);
      if (turn.isOver()) {
        // The player was closed, or something else was opened in it.
        if (Result.isSuccess(result)) discard(server, result.success);
        return;
      }
      nav.settle(
        view,
        show(
          Result.isSuccess(result)
            ? { kind: "Open", planned: result.success }
            : {
                kind: "Failed",
                problem: Problem.of(result.failure, {
                  before: `${what.item.title} could not start.`,
                }),
                retry: attempt,
              },
        ),
        server.machineIdentifier,
      );
    };
    if (mode === "none") nav.settle(view, show({ kind: "Opening" }));
    else nav.go(view, show({ kind: "Opening" }), mode, server.machineIdentifier);
    await attempt();
  }

  return {
    /** From where it was left, or from its start. It may be on another server than the page. */
    play: (item: MediaItem, from: "Resume" | "Start" = "Resume", server: VerifiedServer = here) => {
      items.remember(item, server);
      if (from === "Resume")
        return open({ item }, prepare(client, server, item), "push", { server });
      const load = prepare(client, server, item, { atSeconds: () => 0 }).pipe(
        Effect.map((planned): Planned => ({ ...planned, item: anew(planned.item) })),
      );
      return open({ item: anew(item) }, load, "push", { server });
    },

    /** Plays what the address names, over `view`. */
    playLinked: (item: MediaItem, view: View) =>
      open({ item }, prepare(client, here, item), "none", { view }),

    /** Plays `item` in place of what is playing, with the quality picked there. */
    playNext: (item: MediaItem, quality: Quality | undefined) => {
      items.remember(item);
      return open({ item }, prepare(client, here, item, { quality }), "replace");
    },

    /** A tuner can take over ten seconds to deliver. */
    tune: (channel: Channel) => {
      preloadEngine("channel");
      const { id: ratingKey, title } = channel;
      return open(
        { item: { ratingKey, key: "", type: "channel", title }, channel },
        client
          .liveStream(here, channel)
          .pipe(Effect.flatMap((stream) => prepareLive(client, here, channel, stream))),
        "push",
      );
    },
  };
}

export type Player = ReturnType<typeof playing>;
