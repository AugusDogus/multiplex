/** The profile pictures of the people the viewer watches with. Rooms themselves name no pictures. */
import { Result } from "effect";
import {
  createContext,
  type ReactNode,
  useCallback,
  useContext,
  useEffect,
  useMemo,
  useRef,
  useState,
} from "react";
import type { Session } from "../client/auth";
import { Avatar as PlexAvatar, type HomeUser } from "../client/home";
import type { WebClient } from "../client/index";
import { Avatar, AvatarFallback, AvatarImage } from "../components/ui/avatar";
import { Account } from "../components/v1/account";
import { runResult } from "./run";

type Pictures = {
  readonly of: (userId: number) => string | undefined;
  /** Somebody is shown who may be a friend, so the list of friends is worth reading. */
  readonly want: () => void;
};

const PicturesContext = createContext<Pictures>({ of: () => undefined, want: () => {} });

type Pictured = { readonly id: number; readonly thumb?: string | null | undefined };

const byId = (people: readonly Pictured[]) =>
  new Map(
    people.flatMap(({ id, thumb }): readonly (readonly [number, string])[] => {
      const picture = PlexAvatar.httpsOnly(thumb ?? undefined);
      return picture === undefined ? [] : [[id, picture]];
    }),
  );

/** Knows the viewer and their Plex Home, and reads the friends once somebody else is on screen. */
export function PeoplePictures(props: {
  readonly client: WebClient;
  readonly session: Session;
  readonly homeUsers: readonly HomeUser[];
  readonly children: ReactNode;
}) {
  const { client, session, homeUsers } = props;
  const [friends, setFriends] = useState<readonly Pictured[]>([]);
  const asked = useRef<string>(undefined);
  const want = useCallback(() => {
    if (asked.current === session.token) return;
    asked.current = session.token;
    // Without them everybody still has their initials.
    void runResult(client.friends(session)).then((result) => {
      if (Result.isSuccess(result) && asked.current === session.token) setFriends(result.success);
    });
  }, [client, session]);
  const pictures = useMemo(() => {
    const known = byId([...friends, ...homeUsers, session.user]);
    return { of: (userId: number) => known.get(userId), want };
  }, [friends, homeUsers, session.user, want]);
  return <PicturesContext.Provider value={pictures}>{props.children}</PicturesContext.Provider>;
}

/** Pictures by account, for as long as `isShown` anybody is. */
export function usePictures(isShown: boolean) {
  const { of, want } = useContext(PicturesContext);
  useEffect(() => {
    if (isShown) want();
  }, [isShown, want]);
  return of;
}

export function Faces(props: {
  readonly people: readonly { readonly id: number; readonly title: string }[];
  readonly className: string;
}) {
  const pictureOf = usePictures(props.people.length > 0);
  return (
    <span className="flex -space-x-2" aria-hidden="true">
      {props.people.slice(0, 4).map((person) => {
        const picture = pictureOf(person.id);
        return (
          <Avatar key={person.id} className={props.className}>
            {picture === undefined ? null : <AvatarImage src={picture} alt="" />}
            <AvatarFallback className="text-[10px]">
              {Account.initials(person.title).slice(0, 1)}
            </AvatarFallback>
          </Avatar>
        );
      })}
    </span>
  );
}
