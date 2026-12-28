/** Carrying out what a Watch Together room says on a media element. */
import { Arbiter, type ArbiterAction, Drift } from "./arbiter";
import { BufferReadiness } from "./readiness";

/** A directive from the room: where playback should be and how to get there. */
export type SyncCommand = {
  readonly seq: number;
  /** The room's own command this came under. Ticks correct the player under the same one. */
  readonly commandId: number;
  /** Where the room was at `atMs`. A player that loads first gets there later, and the room plays on. */
  readonly positionMs: number;
  readonly atMs: number;
  readonly paused: boolean;
  readonly action: ArbiterAction;
};

export const SyncCommand = {
  /** Where the room is by now. */
  roomMs: ({ positionMs, atMs, paused }: SyncCommand) =>
    positionMs + (paused ? 0 : Math.max(0, Date.now() - atMs)),
} as const;

/** How close to its end a video counts as finished. */
const endSlackSeconds = 0.5;

/** The furthest a jump aims ahead. */
const maxLeadMs = 10_000;

/** A picture is always held for this long. For longer only while another jump would take as long. */
const maxHoldMs = 5_000;

/** How much of a buffer after a place makes it playable. */
const bufferedSeconds = 0.5;

type Player = Pick<
  HTMLMediaElement,
  "ended" | "seeking" | "readyState" | "duration" | "buffered" | "play" | "pause"
> & { currentTime: number; playbackRate: number; readonly paused: boolean };

/** Where the buffer that holds `seconds` ends. */
function bufferEnd({ buffered }: Player, seconds: number) {
  for (let i = 0; i < buffered.length; i++)
    if (buffered.start(i) <= seconds && seconds <= buffered.end(i)) return buffered.end(i);
  return undefined;
}

const isBuffered = (el: Player, seconds: number) =>
  (bufferEnd(el, seconds) ?? 0) >= seconds + bufferedSeconds;

/** What to aim ahead by for a jump that takes `tookMs`. A player that is quick enough needs nothing. */
const leadFor = (tookMs: number, marginMs: number) =>
  tookMs <= Drift.hardSeekThresholdMs
    ? 0
    : Math.min(maxLeadMs, tookMs + Math.min(marginMs, tookMs / 2));

/**
 * How long jumps take on this page. The room does not wait, so a jump to where it is now lands behind
 * by that much, and has to aim ahead instead. Too far costs a moment of holding the picture, too
 * short costs another jump.
 */
function jumpCosts() {
  /**
   * What the last few jumps inside the buffer took. A browser decodes from the keyframe before the
   * place it goes to, which can take seconds and differs from place to place, so the longest counts.
   */
  let insideMs: readonly number[] = [];
  /** How long the last jump out of the buffer waited for data, and then until it could play. */
  let outside = { waitedMs: 0, thenMs: 0 };
  return {
    wentInside(tookMs: number) {
      insideMs = [...insideMs.slice(-2), tookMs];
    },
    wentOutside(waitedMs: number, thenMs: number) {
      outside = { waitedMs, thenMs };
    },
    /** How far ahead of the room to aim now, and whether the player has to load for it. */
    aim(el: Player, roomMs: number) {
      // More data may still have been on its way after a load, so that is only a first guess.
      const decodeMs = insideMs.length > 0 ? Math.max(...insideMs) : outside.thenMs;
      const leadMs = leadFor(decodeMs, 500);
      if (isBuffered(el, (roomMs + leadMs) / 1_000)) return { leadMs, loads: false };
      const loadMs = outside.waitedMs + Math.max(decodeMs, outside.thenMs);
      // Where decoding is quick, a jump that lands short is put right from the buffer for free.
      return { leadMs: leadFor(loadMs, leadMs === 0 ? 0 : 500), loads: true };
    },
  };
}

/** What a player lands with, to tell how fast its buffer fills. */
type Landing = { readonly atMs: number; readonly endSeconds: number };

/** How long until the buffer reaches `aimMs`, which moves on too. Too early to tell counts as soon. */
function fillsInMs(el: Player, landing: Landing, aimMs: number) {
  const sinceMs = Date.now() - landing.atMs;
  if (sinceMs < 1_000) return 0;
  const end = bufferEnd(el, el.currentTime) ?? el.currentTime;
  const speed = ((end - landing.endSeconds) * 1_000) / sinceMs;
  return speed > 1 ? (aimMs - end * 1_000) / (speed - 1) : Number.POSITIVE_INFINITY;
}

export const Follower = {
  make: (
    media: () => Player | null,
    /** The room started playback, or the browser refused to. */
    onPlayed: (isBlocked: boolean) => void,
  ) => {
    let command: SyncCommand | undefined;
    /** The newest command carried out. */
    let done: SyncCommand | undefined;
    let timer: ReturnType<typeof setTimeout> | undefined;
    /** Whether the next seek that begins is the room's, and not the viewer's. */
    let isRoomsSeek = false;
    /** The seek under way, and since when the element has had the data for it. */
    let jump:
      | { readonly atMs: number; readonly isRooms: boolean; readonly dataAtMs: number | undefined }
      | undefined;
    let landing: Landing | undefined;
    /** Plays on behind the room, because the buffer will reach the room sooner than a jump would. */
    let isCatchingUp = false;
    const costs = jumpCosts();

    /** Plays at `rate` for a while, then normally. */
    function pace(el: Player, rate: number, forMs: number) {
      clearTimeout(timer);
      el.playbackRate = rate;
      timer = setTimeout(() => {
        el.playbackRate = 1;
      }, forMs);
    }

    /**
     * Holds the picture until the room gets to where this player already is. That is exact and loads
     * nothing, unlike a seek back. At speed 0 the element still counts as playing, so neither the
     * room nor the viewer is told of a pause.
     */
    function hold(el: Player, playerMs: number, roomMs: number) {
      const aheadMs = playerMs - roomMs;
      const longestMs = Math.max(maxHoldMs, costs.aim(el, roomMs).leadMs);
      if (aheadMs <= Drift.softThresholdMs || aheadMs > longestMs) return false;
      pace(el, 0, aheadMs);
      return true;
    }

    function jumpTo(el: Player, roomMs: number, leadMs: number) {
      isCatchingUp = false;
      const end = Math.max(roomMs / 1_000, el.duration - endSlackSeconds);
      isRoomsSeek = true;
      el.currentTime = Math.min((roomMs + leadMs) / 1_000, end);
    }

    /** Jumps to the room as soon as the buffer has it, aimed ahead by what that takes. */
    function catchUp() {
      const el = media();
      if (!isCatchingUp || !el || !command || command.paused || el.paused) return;
      const playerMs = BufferReadiness.measuredPositionMs(el);
      const roomMs = SyncCommand.roomMs(command);
      if (playerMs === undefined) return;
      const { leadMs, loads } = costs.aim(el, roomMs);
      if (roomMs - playerMs <= Drift.hardSeekThresholdMs) isCatchingUp = false;
      else if (!loads) jumpTo(el, roomMs, leadMs);
    }

    function carryOut() {
      const el = media();
      const target = command;
      // Before metadata loads, seeks and play() are lost; `apply` runs again once it has.
      if (!el || !target || el.readyState < 1) return;
      const { action, paused } = target;
      const roomMs = SyncCommand.roomMs(target);
      const jumps = action.kind === "hard_seek";
      // The room's clock runs on past the end. Playing an ended video would start it over.
      const beforeEnd = jumps && roomMs / 1_000 < el.duration - endSlackSeconds;
      if (el.ended && !paused && !beforeEnd) return;
      // A reload (track or quality change) re-runs this on new metadata; never replay an old seek.
      const isNew = done?.seq !== target.seq;
      const isCorrection = isNew && done?.commandId === target.commandId;
      done = target;
      const follows = !paused && !el.paused;
      const playerMs = BufferReadiness.measuredPositionMs(el);
      if (isCorrection && follows && playerMs !== undefined)
        if ((jumps || el.playbackRate === 0) && hold(el, playerMs, roomMs)) return;
      clearTimeout(timer);
      el.playbackRate = 1;
      isCatchingUp = false;
      // Going on after a pause, the player is there already or on its way. A seek would decode that
      // place again.
      const offMs = Math.abs(el.currentTime * 1_000 - roomMs);
      const isThere = !paused && el.paused && offMs <= Drift.hardSeekThresholdMs;
      if (jumps && isNew && !isThere) {
        const { leadMs, loads } = follows ? costs.aim(el, roomMs) : { leadMs: 0, loads: false };
        isCatchingUp =
          loads && isCorrection && landing !== undefined && fillsInMs(el, landing, roomMs) < leadMs;
        if (!isCatchingUp) jumpTo(el, roomMs, leadMs);
      }
      // A nudge closes its drift in bounded time; then return to 1.0x rather than overshooting.
      if (action.kind === "soft_nudge") pace(el, action.rate, Arbiter.nudgeDurationMs(action));
      if (paused && !el.paused) el.pause();
      if (!paused && el.paused)
        el.play().then(
          () => onPlayed(false),
          () => onPlayed(true),
        );
    }

    return {
      /** Carries out a new command, or the last one again on a stream that just loaded. */
      apply(next: SyncCommand | undefined) {
        command = next;
        carryOut();
      },
      /** The element began to seek, for the room or for the viewer. */
      seeking() {
        const el = media();
        if (!el) return;
        const atMs = Date.now();
        const dataAtMs = isBuffered(el, el.currentTime) ? atMs : undefined;
        jump = { atMs, isRooms: isRoomsSeek, dataAtMs };
        isRoomsSeek = false;
        landing = undefined;
      },
      /** The element has loaded more, or has what it needs to play: a seek may have landed. */
      loaded() {
        const el = media();
        if (!el) return;
        const nowMs = Date.now();
        const playerMs = BufferReadiness.measuredPositionMs(el);
        if (jump && jump.dataAtMs === undefined && isBuffered(el, el.currentTime))
          jump = { ...jump, dataAtMs: nowMs };
        if (playerMs === undefined) return;
        if (!jump) return catchUp();
        const { atMs, isRooms, dataAtMs = nowMs } = jump;
        jump = undefined;
        landing = { atMs: nowMs, endSeconds: bufferEnd(el, el.currentTime) ?? el.currentTime };
        if (dataAtMs === atMs) costs.wentInside(nowMs - atMs);
        else costs.wentOutside(dataAtMs - atMs, nowMs - dataAtMs);
        if (!command || command.paused || el.paused) return;
        // Without the room's link a seek of the viewer's is no command, and nobody is to follow.
        if (!isRooms && command.atMs < atMs - 500) return;
        if (isRooms && hold(el, playerMs, SyncCommand.roomMs(command))) return;
        isCatchingUp = true;
        catchUp();
      },
      stop: () => clearTimeout(timer),
    };
  },
} as const;
