import type { TrackDelivery } from "../client/playback";

/** What the server streams for an audio/subtitle pick: the delivery and the chosen stream IDs. */
export type TrackSelection = {
  readonly delivery: TrackDelivery;
  readonly audioId: string;
  /** A subtitle stream ID, or `off`. */
  readonly subtitleId: string;
};

/** The subtitle the server renders (WebVTT sidecar or burned in); client-rendered and Off need none. */
const serverSubtitle = (s: TrackSelection) =>
  s.delivery.kind === "Transcoded" && s.delivery.subtitles !== "off" ? s.subtitleId : undefined;

const sameDelivery = (a: TrackDelivery, b: TrackDelivery) =>
  a.kind === b.kind &&
  (a.kind === "ServerDefault" || (b.kind === "Transcoded" && a.subtitles === b.subtitles));

export const TrackSelection = {
  /**
   * Whether a new pick can keep the current stream. Both the delivery mode and the stream IDs
   * count: moving between two embedded text subtitles (sidecar to sidecar) or two bitmap ones
   * (burn to burn) must re-plan, or the old subtitle stays on screen. Client-rendered picks keep
   * the stream, since the server renders nothing for them.
   */
  same: (a: TrackSelection, b: TrackSelection) =>
    a.audioId === b.audioId &&
    serverSubtitle(a) === serverSubtitle(b) &&
    sameDelivery(a.delivery, b.delivery),
} as const;
