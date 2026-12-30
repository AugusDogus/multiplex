import { Pause, Play, Volume2, VolumeX } from "lucide-react";
import { type CSSProperties, useEffect, useRef, useState } from "react";
import { clock, filmPart } from "./filmPart";
import roof from "./pictures/roof.webp";
import { type Room, rooms } from "./rooms";
import { useLessMotion } from "./useLessMotion";

type LightVars = CSSProperties & Record<"--screen-x" | "--screen-y", string>;

/** Where in the room its light comes from: the middle of the screen. */
const lightFrom = ({ screen }: Room): LightVars => ({
  "--screen-x": `${screen.left + screen.width / 2}%`,
  "--screen-y": `${screen.top + screen.height / 2}%`,
});

/**
 * A house with its front wall gone: six homes that watch one film. One hidden player draws all six
 * screens, so a click in any room stops every one at the same picture. The lamps go down while the
 * film plays and its picture lights the rooms, and they come up again when somebody pauses.
 */
export function Building() {
  const house = useRef<HTMLDivElement>(null);
  const film = useRef<HTMLVideoElement>(null);
  const isStill = useLessMotion();
  const [arrived, setArrived] = useState(0);
  const [phase, setPhase] = useState<"Waiting" | "Playing" | "Paused">("Waiting");
  const isPaused = phase === "Paused";
  const [isMuted, setMuted] = useState(true);
  const [seconds, setSeconds] = useState(0);
  /** The room that pressed last. */
  const [pressed, setPressed] = useState<string>();
  const isReady = arrived >= rooms.length;

  useEffect(() => {
    const player = film.current;
    if (!player || !isReady) return;
    const pictures = Array.from(house.current?.querySelectorAll("canvas") ?? [], (canvas) => ({
      canvas,
      brush: canvas.getContext("2d"),
    }));
    let next = 0;
    const draw = () => {
      for (const { canvas, brush } of pictures)
        brush?.drawImage(player, 0, 0, canvas.width, canvas.height);
      setSeconds(Math.floor(player.currentTime));
      next = player.requestVideoFrameCallback(draw);
    };
    next = player.requestVideoFrameCallback(draw);
    return () => player.cancelVideoFrameCallback(next);
  }, [isReady]);

  useEffect(() => {
    if (!isReady) return;
    if (isStill) {
      film.current?.pause();
      setPhase("Paused");
    } else film.current?.play().catch(() => setPhase("Paused"));
  }, [isReady, isStill]);

  // Nobody watches a house they have scrolled past.
  useEffect(() => {
    const player = film.current;
    if (!player || !house.current || !isReady) return;
    let isWaiting = false;
    const seen = new IntersectionObserver(([entry]) => {
      if (!entry) return;
      if (!entry.isIntersecting && !player.paused) {
        isWaiting = true;
        player.pause();
      } else if (entry.isIntersecting && isWaiting) {
        isWaiting = false;
        void player.play().catch(() => {});
      }
    });
    seen.observe(house.current);
    return () => seen.disconnect();
  }, [isReady]);

  function press(room?: Room) {
    const player = film.current;
    if (!player) return;
    setPressed(room?.name);
    if (player.paused) void player.play().catch(() => {});
    else player.pause();
  }

  return (
    <div className="site-house" ref={house} data-paused={isPaused ? "" : undefined}>
      <img src={roof} alt="" width={1116} height={208} className="site-roof" />
      {isReady ? (
        <video
          ref={film}
          aria-hidden="true"
          loop
          muted={isMuted}
          playsInline
          onPlaying={() => setPhase("Playing")}
          onPause={() => setPhase("Paused")}
          className="pointer-events-none absolute size-px opacity-0"
        >
          <source src={filmPart.webm} type='video/webm; codecs="av01.0.04M.08, opus"' />
          <source src={filmPart.mp4} type="video/mp4" />
        </video>
      ) : null}
      <div className="site-front">
        <div className="site-sign">
          <button type="button" onClick={() => press()}>
            {isPaused ? (
              <Play aria-hidden="true" className="fill-current" />
            ) : (
              <Pause aria-hidden="true" className="fill-current" />
            )}
            {isPaused ? "Play everywhere" : "Pause everywhere"}
          </button>
          <button
            type="button"
            aria-label={isMuted ? "Turn the film’s sound on" : "Turn the film’s sound off"}
            onClick={() => setMuted(!isMuted)}
          >
            {isMuted ? <VolumeX aria-hidden="true" /> : <Volume2 aria-hidden="true" />}
          </button>
        </div>
        <div className="site-floors">
          {rooms.map((room) => (
            <div key={room.name} className="site-home">
              <button
                type="button"
                aria-label={`${isPaused ? "Play" : "Pause"} in the ${room.name}, and so in every room`}
                onClick={() => press(room)}
                className="site-room"
                style={lightFrom(room)}
              >
                <img
                  src={room.picture}
                  loading="lazy"
                  alt=""
                  onLoad={() => setArrived((count) => count + 1)}
                  onError={() => setArrived((count) => count + 1)}
                  className="site-room-picture"
                />
                <canvas aria-hidden="true" width={3} height={2} className="site-room-light" />
                <span
                  className="site-screen"
                  style={{
                    left: `${room.screen.left}%`,
                    top: `${room.screen.top}%`,
                    width: `${room.screen.width}%`,
                    height: `${room.screen.height}%`,
                    borderRadius: `${room.corner}cqw`,
                  }}
                >
                  <img src={filmPart.still} alt="" className="site-film" />
                  <canvas
                    aria-hidden="true"
                    width={room.pixels}
                    height={Math.round((room.pixels * 9) / 16)}
                    className="site-film"
                  />
                  <span
                    aria-hidden="true"
                    className="site-controls"
                    data-shown={isPaused ? "" : undefined}
                  >
                    <span
                      className="site-play"
                      data-pressed={pressed === room.name ? "" : undefined}
                    >
                      <Play className="size-1/2 fill-current" />
                    </span>
                    <span className="site-progress">
                      {clock(filmPart.from + seconds)}
                      <progress max={filmPart.length} value={filmPart.from + seconds} />
                      {clock(filmPart.length)}
                    </span>
                  </span>
                </span>
              </button>
            </div>
          ))}
        </div>
      </div>
    </div>
  );
}
