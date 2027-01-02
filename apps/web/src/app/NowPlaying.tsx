/** Who watches on the server right now. */
import { Pause } from "lucide-react";
import { useEffect, useRef } from "react";
import type { Playing } from "../client/activity";
import type { Session } from "../client/auth";
import { Format } from "../client/format";
import { LoadFailed } from "../components/ui/problem";
import { MediaProgressBar } from "../components/v1/MediaProgressBar";
import { useKept } from "./kept";
import { theServer } from "./pageCache";
import { namesOf, PlayedRow, ViewerFace } from "./playedTitle";
import { ServerSkelly } from "./ServerFrame";
import type { ServerPartProps } from "./ServerPage";
import { usePageCache } from "./warm";

/** How long after an answer the server is asked again. */
const everyMs = 5_000;

/** Runs `look` over and over, each time a while after the last one is done, while anybody looks. */
function useLooking(look: () => Promise<unknown>) {
  const latest = useRef(look);
  latest.current = look;
  useEffect(() => {
    let timer: ReturnType<typeof setTimeout> | undefined;
    let isOver = false;
    const wait = () => {
      clearTimeout(timer);
      if (!isOver && document.visibilityState !== "hidden") timer = setTimeout(again, everyMs);
    };
    const again = () => void latest.current().then(wait);
    const onVisible = () => {
      clearTimeout(timer);
      if (document.visibilityState !== "hidden") again();
    };
    wait();
    document.addEventListener("visibilitychange", onVisible);
    return () => {
      isOver = true;
      clearTimeout(timer);
      document.removeEventListener("visibilitychange", onVisible);
    };
  }, []);
}

export function NowPlaying({ client, catalog, user, onOpenKey }: ServerPartProps) {
  const { playing } = usePageCache();
  const load = () => client.activity.playing(catalog.server);
  const { state, retry } = useKept(playing, theServer, load, "All");
  useLooking(() => playing.read(theServer, load, 0));

  if (state.kind === "Loading") return <ServerSkelly tab="Now" />;
  if (state.kind === "Failed")
    return <LoadFailed what="who is watching" problem={state.problem} onRetry={retry} />;
  if (state.value.length === 0)
    return <p className="text-muted-foreground text-sm">Nobody is watching right now.</p>;
  return (
    <ul className="flex flex-col gap-3" aria-label="Now playing">
      {state.value.map((one) => (
        <li key={one.id}>
          <Watching playing={one} user={user} onOpenKey={onOpenKey} />
        </li>
      ))}
    </ul>
  );
}

/** Whether the server converts it, and how fast it goes out. */
const delivery = ({ converts, kbps }: Playing) =>
  [
    converts.length === 0 ? "Original" : `Converting ${converts.join(" and ")}`,
    kbps === undefined || kbps <= 0 ? undefined : Format.bitrate(kbps),
  ]
    .filter((part) => part !== undefined)
    .join(" · ");

function Watching(props: {
  readonly playing: Playing;
  readonly user: Session["user"];
  readonly onOpenKey: (ratingKey: string) => void;
}) {
  const { playing, user } = props;
  const { title, device, duration, offset } = playing;
  const { id } = playing.viewer;
  const viewer = { id, name: namesOf([playing.viewer], user)(id) };
  return (
    <PlayedRow
      title={title}
      onOpenKey={props.onOpenKey}
      className="bg-card/60 border-border/70 items-stretch rounded-[14px] border p-3"
      pictureClass="w-16 self-start rounded-md sm:w-20"
      over={
        playing.isPaused ? (
          <span className="absolute inset-0 flex items-center justify-center bg-black/60 text-white">
            <Pause className="size-5 fill-current" role="img" aria-label="Paused" />
          </span>
        ) : null
      }
    >
      <span className="mt-1 flex min-w-0 items-center gap-1.5 text-xs">
        <ViewerFace viewer={viewer} user={user} className="size-5" />
        <span className="shrink-0 font-medium">{viewer.name}</span>
        <span className="text-muted-foreground truncate">{device.join(" · ")}</span>
      </span>
      <span className="text-muted-foreground truncate text-xs tabular-nums">
        {delivery(playing)}
      </span>
      {duration === undefined || duration <= 0 ? (
        <span className="text-muted-foreground mt-auto text-xs">Live</span>
      ) : (
        <span className="text-muted-foreground mt-auto flex items-center gap-3 pt-1 text-xs tabular-nums">
          <MediaProgressBar
            value={(offset / duration) * 100}
            className="bg-muted h-1 flex-1 overflow-hidden rounded-full"
            fillClassName="bg-foreground rounded-full"
          />
          <span className="min-w-14 text-right">{Format.remainingTime(duration, offset)}</span>
        </span>
      )}
    </PlayedRow>
  );
}
