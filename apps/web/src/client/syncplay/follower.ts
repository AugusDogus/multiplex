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

/** The longest a picture is held. Landing further ahead than this, another jump is over sooner. */
const maxHoldMs = 5_000;

/** How much of a buffer after a place makes a jump there take no time. */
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

/**
 * How far ahead of the room to aim a jump that has to load, when the last one took `tookMs`. The room
 * does not wait, so a jump to where it is now lands behind. How long loading takes varies, so this
 * aims a little further than that: landing ahead costs a moment of holding the picture, landing
 * behind costs more loading. A player that is quick enough needs none of it.
 */
const leadFor = (tookMs: number) =>
  tookMs <= Drift.hardSeekThresholdMs ? 0 : Math.min(maxLeadMs, tookMs + Math.min(500, tookMs / 2));

/** What a player lands with, to tell how fast its buffer fills. */
type Landing = { readonly atMs: number; readonly endSeconds: number };

/** How long until the buffer reaches `roomMs`, which moves on too. Too early to tell counts as soon. */
function fillsInMs(el: Player, landing: Landing, roomMs: number) {
  const sinceMs = Date.now() - landing.atMs;
  if (sinceMs < 1_000) return 0;
  const end = bufferEnd(el, el.currentTime) ?? el.currentTime;
  const speed = ((end - landing.endSeconds) * 1_000) / sinceMs;
  return speed > 1 ? (roomMs - end * 1_000) / (speed - 1) : Number.POSITIVE_INFINITY;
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
    /** Where the next seek was aimed, until the element says that it began. */
    let aimed: number | undefined;
    /** The seek under way. `isRooms` is false for one of the viewer's. */
    let jump:
      | { readonly atMs: number; readonly isRooms: boolean; readonly isBuffered: boolean }
      | undefined;
    let landing: Landing | undefined;
    /** Plays on behind the room, because the buffer will reach the room sooner than a jump would. */
    let isCatchingUp = false;
    /** How long the last jump that had to load took. */
    let tookMs = 0;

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
    function hold(el: Player, aheadMs: number) {
      if (aheadMs <= Drift.softThresholdMs || aheadMs > maxHoldMs) return false;
      pace(el, 0, aheadMs);
      return true;
    }

    function jumpTo(el: Player, roomMs: number, leadMs: number) {
      isCatchingUp = false;
      const end = Math.max(roomMs / 1_000, el.duration - endSlackSeconds);
      aimed = Math.min((roomMs + leadMs) / 1_000, end);
      el.currentTime = aimed;
    }

    /** Jumps to the room as soon as the buffer has it, which takes no time. */
    function catchUp() {
      const el = media();
      if (!isCatchingUp || !el || !command || command.paused || el.paused) return;
      const playerMs = BufferReadiness.measuredPositionMs(el);
      const roomMs = SyncCommand.roomMs(command);
      if (playerMs === undefined) return;
      if (roomMs - playerMs <= Drift.hardSeekThresholdMs) isCatchingUp = false;
      else if (isBuffered(el, roomMs / 1_000)) jumpTo(el, roomMs, 0);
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
        if ((jumps || el.playbackRate === 0) && hold(el, playerMs - roomMs)) return;
      clearTimeout(timer);
      el.playbackRate = 1;
      isCatchingUp = false;
      if (jumps && isNew) {
        const loads = follows && !isBuffered(el, roomMs / 1_000);
        isCatchingUp =
          loads && isCorrection && landing !== undefined && fillsInMs(el, landing, roomMs) < tookMs;
        if (!isCatchingUp) jumpTo(el, roomMs, loads ? leadFor(tookMs) : 0);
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
        const seconds = el.currentTime;
        const isRooms = aimed !== undefined;
        aimed = undefined;
        landing = undefined;
        jump = { atMs: Date.now(), isRooms, isBuffered: isBuffered(el, seconds) };
      },
      /** The element has loaded more, or has what it needs to play: a seek may have landed. */
      loaded() {
        const el = media();
        const playerMs = el ? BufferReadiness.measuredPositionMs(el) : undefined;
        if (!el || playerMs === undefined) return;
        if (!jump) return catchUp();
        const { atMs, isRooms, isBuffered: wasBuffered } = jump;
        jump = undefined;
        landing = {
          atMs: Date.now(),
          endSeconds: bufferEnd(el, el.currentTime) ?? el.currentTime,
        };
        if (!wasBuffered) tookMs = Date.now() - atMs;
        if (!command || command.paused || el.paused) return;
        // Without the room's link a seek of the viewer's is no command, and nobody is to follow.
        if (!isRooms && command.atMs < atMs - 500) return;
        if (isRooms && hold(el, playerMs - SyncCommand.roomMs(command))) return;
        isCatchingUp = true;
        catchUp();
      },
      stop: () => clearTimeout(timer),
    };
  },
} as const;
