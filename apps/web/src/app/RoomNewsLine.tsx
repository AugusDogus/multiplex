/** Says over the picture what somebody else in the room just did. */
import { useEffect, useMemo, useRef, useState } from "react";
import type { Session } from "../client/auth";
import { RoomNews, type RoomPerson } from "../client/syncplay/roomNews";
import { SeatName } from "../client/syncplay/seatName";
import type { SyncPlaySession } from "../client/syncplay/session";
import type { Room } from "../client/together";
import { People } from "../components/ui";
import { Avatar, AvatarFallback, AvatarImage } from "../components/ui/avatar";
import { usePhoneLayout } from "../components/ui/playerSurface";
import { clock } from "../components/ui/Scrubber";
import { Account } from "../components/v1/account";
import { cn } from "../lib/utils";
import { usePictures } from "./pictures";

const shownMs = 4_000;

/** One line at a time. */
export type NewsLine = {
  readonly shown: RoomNews | undefined;
  /** Somebody came or went while the line said why the picture stopped or jumped. */
  readonly waiting: RoomNews | undefined;
};

const isPresence = (news: RoomNews) => news.kind === "Joined" || news.kind === "Left";

export const NewsLine = {
  empty: { shown: undefined, waiting: undefined } satisfies NewsLine,
  /** The newest takes the place of the one before, but coming and going lets a pause be read. */
  add: (line: NewsLine, news: RoomNews): NewsLine =>
    line.shown !== undefined && isPresence(news) && !isPresence(line.shown)
      ? { ...line, waiting: news }
      : { shown: news, waiting: isPresence(news) ? undefined : line.waiting },
  /** The viewer has had time to read it. */
  next: (line: NewsLine): NewsLine => ({ shown: line.waiting, waiting: undefined }),
  words: (news: RoomNews): string => {
    switch (news.kind) {
      case "Paused":
        return "paused";
      case "Resumed":
        return "resumed";
      case "Jumped":
        return `jumped to ${clock(news.toMs / 1_000)}`;
      case "Joined":
        return "joined";
      case "Left":
        return "left";
    }
  },
} as const;

/** Whom a seat belongs to, by the name the room lists for them and never by the seat's own. */
export function roomPerson(
  username: string | null,
  members: Room["users"],
  me: Pick<Session["user"], "id" | "username">,
): RoomPerson {
  const account = username === null ? undefined : SeatName.account(username);
  const isPlain = username !== null && !username.startsWith("{");
  const member = members.find((one) =>
    isPlain ? People.isSame(one.title, username) : one.id === account,
  );
  const id = account ?? member?.id;
  const you = id === me.id || (isPlain && People.isSame(username, me.username));
  if (member !== undefined) return { key: String(member.id), name: member.title, you };
  const name = isPlain ? username.replace(/_+$/, "") : "Someone";
  return { key: account === undefined ? name.toLowerCase() : String(account), name, you };
}

export function useRoomNews(
  sync: SyncPlaySession,
  session: Session,
  members: Room["users"],
  /** Whether the player shows, rather than the lobby. */
  isWatching: boolean,
  isMoving: () => boolean,
): RoomNews | undefined {
  const [line, setLine] = useState<NewsLine>(NewsLine.empty);
  const latest = useRef({ session, members, isWatching, isMoving });
  latest.current = { session, members, isWatching, isMoving };

  useEffect(() => {
    const hear = RoomNews.listener({
      sync,
      person: (username) =>
        roomPerson(username, latest.current.members, latest.current.session.user),
      isWatching: () => latest.current.isWatching,
      isMoving: () => latest.current.isMoving(),
    });
    return sync.subscribe((event) => {
      const news = hear(event);
      if (news.length > 0) setLine((now) => news.reduce(NewsLine.add, now));
    });
  }, [sync]);

  const { shown } = line;
  useEffect(() => {
    if (shown === undefined) return;
    const timer = setTimeout(() => setLine(NewsLine.next), shownMs);
    return () => clearTimeout(timer);
  }, [shown]);
  useEffect(() => {
    if (!isWatching) setLine(NewsLine.empty);
  }, [isWatching]);
  return shown;
}

/**
 * At the right under Close, or in its place while the controls are away: clear of the title, of
 * subtitles, of what a skip adds up to and of the notices on the left.
 */
export function RoomNewsLine(props: { readonly news: RoomNews | undefined }) {
  const { news } = props;
  const { phone } = usePhoneLayout();
  const pictureOf = usePictures(true);
  const picture = useMemo(
    () => (news === undefined ? undefined : pictureOf(Number(news.who.key))),
    [news, pictureOf],
  );
  return (
    <div
      role="status"
      className={cn(
        "pointer-events-none absolute right-[max(1.5rem,var(--edge-x))] z-30 flex justify-end transition-[top] duration-200 motion-reduce:transition-none group-data-[chrome=hidden]/transport:top-6",
        phone
          ? // An open menu is nearly as tall as the picture there, so it goes beside that.
            "top-17 max-w-64 group-data-[menu=open]/transport:top-32 group-data-[menu=open]/transport:right-[23rem]"
          : "top-36 max-w-80 xl:top-20",
      )}
    >
      {news === undefined ? null : (
        <p className="animate-in fade-in-0 flex min-w-0 items-center gap-2 rounded-full border border-white/20 bg-black/75 py-1 pr-3.5 pl-1 text-sm text-white shadow-xl backdrop-blur-md duration-150 motion-reduce:animate-none">
          <Avatar className="dark size-6 text-white" aria-hidden="true">
            {picture === undefined ? null : <AvatarImage src={picture} alt="" />}
            <AvatarFallback className="text-[10px]">
              {Account.initials(news.who.name).slice(0, 1)}
            </AvatarFallback>
          </Avatar>
          <span className="flex min-w-0 gap-1">
            <span className="truncate font-medium">{news.who.name}</span>{" "}
            <span className="shrink-0">{NewsLine.words(news)}</span>
          </span>
        </p>
      )}
    </div>
  );
}
