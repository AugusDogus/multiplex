import type { MediaItem } from "../client/library";
import type { TrackDelivery } from "../client/playback";
import { Streams } from "../client/streams";

/** What the server streams for an audio/subtitle pick: the delivery and the chosen stream IDs. */
export type TrackSelection = {
  readonly delivery: TrackDelivery;
  readonly audioId: string;
  /** A subtitle stream ID, or `off`. */
  readonly subtitleId: string;
};

/** The subtitle the server burns in; client-rendered and Off need none. */
const serverSubtitle = (s: TrackSelection) =>
  s.delivery.kind === "Transcoded" && s.delivery.subtitles !== "off" ? s.subtitleId : undefined;

/** The audio and subtitle pair `selectStreams` saves on a part; `subtitleStreamID: 0` is Off. */
export type StreamPair = { readonly audioStreamID?: number; readonly subtitleStreamID: number };

export const StreamPair = {
  /** The tracks `item` plays, which are the server's own unless this app selected others. */
  of: (item: MediaItem): StreamPair => {
    const audio = Streams.currentAudio(item)?.id;
    return {
      ...(audio === undefined ? {} : { audioStreamID: audio }),
      subtitleStreamID: Streams.selectedSubtitle(item)?.id ?? 0,
    };
  },
  same: (a: StreamPair, b: StreamPair) =>
    a.audioStreamID === b.audioStreamID && a.subtitleStreamID === b.subtitleStreamID,
} as const;

const sameDelivery = (a: TrackDelivery, b: TrackDelivery) =>
  a.kind === b.kind &&
  (a.kind === "ServerDefault" || (b.kind === "Transcoded" && a.subtitles === b.subtitles));

export const TrackSelection = {
  /**
   * Whether a new pick can keep the current stream. Both the delivery mode and the stream IDs
   * count: moving between two burned-in subtitles (burn to burn) must re-plan, or the old
   * subtitle stays in the picture. Client-rendered picks keep the stream, since the server
   * renders nothing for them.
   */
  same: (a: TrackSelection, b: TrackSelection) =>
    a.audioId === b.audioId &&
    serverSubtitle(a) === serverSubtitle(b) &&
    sameDelivery(a.delivery, b.delivery),
  /**
   * The complete audio and subtitle pair `selectStreams` saves for `s`; `subtitleStreamID: 0`
   * turns subtitles off. Every write carries both, so the server never keeps one axis of an
   * older pick. Audio is omitted only when the part reports no audio stream.
   */
  streams: (s: TrackSelection): StreamPair => ({
    ...(s.audioId === "" ? {} : { audioStreamID: Number(s.audioId) }),
    subtitleStreamID: s.subtitleId === "off" ? 0 : Number(s.subtitleId),
  }),
} as const;
