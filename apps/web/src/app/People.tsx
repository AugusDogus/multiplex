import { Result } from "effect";
import { Check, Lock } from "lucide-react";
import { type FormEvent, useEffect, useState } from "react";
import type { Session } from "../client/auth";
import {
  Avatar as PlexAvatar,
  type Friend,
  Friends,
  Home as HomeProfile,
  type HomeUser,
} from "../client/home";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { Avatar, AvatarFallback, AvatarImage } from "../components/ui/avatar";
import { Button } from "../components/ui/button";
import { DialogFooter, DialogPanel } from "../components/ui/dialog";
import { Input } from "../components/ui/input";
import { cn } from "../lib/utils";
import { ListSkelly } from "./Loading";
import { Problem } from "../client/problem";
import { LoadFailed, ProblemText } from "../components/ui/problem";
import { runResult } from "./run";

export type Load<A> =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly problem: Problem }
  | { readonly kind: "Loaded"; readonly value: A };

const addFriendsHint = "Add Plex friends at plex.tv to invite them to Watch Together.";

function useFriends(client: WebClient, session: Session) {
  const [friends, setFriends] = useState<Load<readonly Friend[]>>({ kind: "Loading" });
  useEffect(() => {
    let cancelled = false;
    setFriends({ kind: "Loading" });
    runResult(client.friends(session)).then((result) => {
      if (cancelled) return;
      setFriends(
        Result.isSuccess(result)
          ? { kind: "Loaded", value: result.success }
          : { kind: "Failed", problem: Problem.of(result.failure) },
      );
    });
    return () => {
      cancelled = true;
    };
  }, [client, session]);
  return friends;
}

/** Friends as rows to choose from, under who is chosen so far. */
function FriendPicker(props: {
  readonly friends: Load<readonly Friend[]>;
  readonly picked: ReadonlySet<number>;
  readonly onToggle: (id: number) => void;
  readonly onClear: () => void;
  /** Already in the room, so not offered. */
  readonly members?: ReadonlySet<number>;
}) {
  const { friends, picked, members } = props;
  if (friends.kind === "Loading")
    return <ListSkelly name="multiplex-friends" count={3} label="Loading Plex friends" />;
  if (friends.kind === "Failed")
    return <LoadFailed what="your Plex friends" problem={friends.problem} />;
  if (friends.value.length === 0)
    return (
      <p className="text-muted-foreground text-sm">
        No Plex friends to invite yet. {addFriendsHint}
      </p>
    );
  const open = friends.value.filter((friend) => members?.has(friend.id) !== true);
  if (open.length === 0)
    return (
      <p className="text-muted-foreground text-sm">
        Everyone on your Plex friends list is already in this room.
      </p>
    );
  const chosen = open.filter((friend) => picked.has(friend.id));
  return (
    <div className="flex flex-col gap-3">
      {/* Always this tall, so the first pick does not move the list. */}
      <div className="bg-muted/40 flex h-12 items-center gap-3 rounded-lg px-3 text-sm">
        {chosen.length === 0 ? (
          <span className="text-muted-foreground">Select friends below to invite them.</span>
        ) : (
          <>
            <span className="flex -space-x-2" aria-hidden="true">
              {chosen.slice(0, 5).map((friend) => (
                <FriendAvatar
                  key={friend.id}
                  friend={friend}
                  className="ring-background size-7 ring-2"
                />
              ))}
            </span>
            <span className="font-medium">{friendsLabel(chosen.length)} selected</span>
            <Button
              type="button"
              variant="ghost"
              size="sm"
              className="ml-auto"
              onClick={props.onClear}
            >
              Clear
            </Button>
          </>
        )}
      </div>
      <p className="text-muted-foreground text-sm">Plex friends</p>
      <div
        className="-mr-1 flex max-h-72 flex-col gap-1 overflow-y-auto pr-1"
        role="group"
        aria-label="Friends to invite"
      >
        {open.map((friend) => {
          const selected = picked.has(friend.id);
          return (
            <button
              key={friend.id}
              type="button"
              aria-pressed={selected}
              onClick={() => props.onToggle(friend.id)}
              className={cn(
                "hover:bg-accent focus-visible:ring-ring flex cursor-pointer items-center gap-3 rounded-lg px-2.5 py-2 text-left text-sm transition-colors outline-none focus-visible:ring-2",
                selected && "bg-accent",
              )}
            >
              <FriendAvatar friend={friend} className="size-9" />
              <span className="min-w-0 flex-1">
                <span className="line-clamp-1 font-medium">{friend.title}</span>
                {friend.username !== undefined && friend.username !== friend.title ? (
                  <span className="text-muted-foreground line-clamp-1 text-xs">
                    {friend.username}
                  </span>
                ) : null}
              </span>
              <span
                className={cn(
                  "flex size-5 shrink-0 items-center justify-center rounded-full border transition-colors",
                  selected
                    ? "border-primary bg-primary text-primary-foreground"
                    : "border-muted-foreground/30",
                )}
              >
                {selected ? <Check className="size-3.5" strokeWidth={3} /> : null}
              </span>
            </button>
          );
        })}
      </div>
    </div>
  );
}

function FriendAvatar(props: { readonly friend: Friend; readonly className: string }) {
  const { friend } = props;
  const url = Friends.avatar(friend);
  return (
    <Avatar className={props.className}>
      {url ? <AvatarImage src={url} alt="" /> : null}
      <AvatarFallback className="text-xs font-medium">
        {friend.title.slice(0, 1).toUpperCase()}
      </AvatarFallback>
    </Avatar>
  );
}

function usePicked() {
  const [picked, setPicked] = useState<ReadonlySet<number>>(new Set());
  const toggle = (id: number) =>
    setPicked((current) => {
      const next = new Set(current);
      if (next.has(id)) next.delete(id);
      else next.add(id);
      return next;
    });
  return { picked, toggle, clear: () => setPicked(new Set()) };
}

const friendsLabel = (count: number) => `${count} ${count === 1 ? "friend" : "friends"}`;

function PersonChip(props: {
  readonly name: string;
  readonly avatar: string | undefined;
  readonly pressed?: boolean;
  readonly disabled?: boolean;
  readonly detail?: string | undefined;
  readonly onClick: () => void;
}) {
  return (
    <button
      type="button"
      {...(props.pressed === undefined ? {} : { "aria-pressed": props.pressed })}
      disabled={props.disabled === true}
      onClick={props.onClick}
      className={cn(
        "focus-visible:ring-ring inline-flex cursor-pointer items-center gap-2 rounded-full border py-1.5 pr-3 pl-1.5 text-sm transition-colors outline-none focus-visible:ring-2",
        // The one in use cannot be pressed either, but it is not unavailable.
        props.pressed !== true && "disabled:opacity-60",
        props.pressed
          ? "border-primary bg-primary text-primary-foreground"
          : "border-border bg-secondary/60 text-foreground hover:bg-accent",
      )}
    >
      <Avatar className="size-6">
        {props.avatar ? <AvatarImage src={props.avatar} alt={props.name} /> : null}
        <AvatarFallback className="text-foreground text-xs">
          {props.name.slice(0, 1).toUpperCase()}
        </AvatarFallback>
      </Avatar>
      <span className="font-medium">{props.name}</span>
      {props.detail ? <span className="text-xs opacity-75">{props.detail}</span> : null}
      {props.pressed ? <Check className="size-3.5" /> : null}
    </button>
  );
}

type InviteActions = {
  readonly item: MediaItem;
  readonly onStart: (users: readonly number[]) => Promise<void>;
  readonly onCancel: () => void;
};

/** Who to watch with, before the room exists. Fills a dialog. */
export function Invite(
  props: InviteActions & { readonly client: WebClient; readonly session: Session },
) {
  const friends = useFriends(props.client, props.session);
  return <InviteForm {...props} friends={friends} />;
}

export function InviteForm(props: InviteActions & { readonly friends: Load<readonly Friend[]> }) {
  const { friends } = props;
  const { picked, toggle, clear } = usePicked();
  const [starting, setStarting] = useState(false);

  return (
    <>
      <DialogPanel className="flex flex-col gap-3">
        <FriendPicker friends={friends} picked={picked} onToggle={toggle} onClear={clear} />
        {friends.kind === "Failed" ? <StartsAlone /> : null}
      </DialogPanel>
      <DialogFooter>
        <Button type="button" variant="outline" disabled={starting} onClick={props.onCancel}>
          Cancel
        </Button>
        <Button
          type="button"
          loading={starting}
          className="min-w-32"
          onClick={async () => {
            setStarting(true);
            await props.onStart([...picked]);
            setStarting(false);
          }}
        >
          Create room
        </Button>
      </DialogFooter>
    </>
  );
}

/** The same over the video that plays, which goes on meanwhile. */
export function InviteHere(
  props: Omit<InviteActions, "item"> & { readonly client: WebClient; readonly session: Session },
) {
  const friends = useFriends(props.client, props.session);
  const { picked, toggle, clear } = usePicked();
  const [starting, setStarting] = useState(false);
  return (
    <>
      <FriendPicker friends={friends} picked={picked} onToggle={toggle} onClear={clear} />
      {friends.kind === "Failed" ? <StartsAlone /> : null}
      {/* On a phone the panel scrolls, and these stay in reach. */}
      <div className="sticky bottom-0 -m-4 flex justify-end gap-2 bg-black/85 p-4">
        <Button type="button" variant="ghost" disabled={starting} onClick={props.onCancel}>
          Cancel
        </Button>
        <Button
          type="button"
          loading={starting}
          className="min-w-32"
          onClick={async () => {
            setStarting(true);
            await props.onStart([...picked]);
          }}
        >
          Create room
        </Button>
      </div>
    </>
  );
}

const StartsAlone = () => (
  <p className="text-muted-foreground text-sm">The room can still start with just you.</p>
);

type Inviting =
  | { readonly kind: "Picking" }
  | { readonly kind: "Sending" }
  | { readonly kind: "Sent"; readonly count: number }
  | { readonly kind: "Failed"; readonly problem: Problem };

type RoomInvite = {
  readonly client: WebClient;
  readonly session: Session;
  readonly roomId: string;
  readonly members: ReadonlySet<number>;
  readonly onInvited: (friends: readonly Friend[]) => void;
  readonly onDone: () => void;
};

/** More people for a room already open: in a dialog from the lobby, in the panel over the video. */
export function InviteFriends(props: RoomInvite) {
  const friends = useFriends(props.client, props.session);
  return <InviteFriendsForm {...props} friends={friends} />;
}

export function InviteFriendsForm(
  props: RoomInvite & { readonly friends: Load<readonly Friend[]> },
) {
  const { client, session, friends } = props;
  const { picked, toggle, clear } = usePicked();
  const [inviting, setInviting] = useState<Inviting>({ kind: "Picking" });

  async function invite() {
    const chosen =
      friends.kind === "Loaded" ? friends.value.filter((friend) => picked.has(friend.id)) : [];
    setInviting({ kind: "Sending" });
    const result = await runResult(
      client.rooms.invite(
        session,
        props.roomId,
        chosen.map((friend) => friend.id),
      ),
    );
    if (Result.isFailure(result))
      return setInviting({
        kind: "Failed",
        problem: Problem.of(result.failure, { before: "Nobody new was invited." }),
      });
    clear();
    props.onInvited(chosen);
    setInviting({ kind: "Sent", count: chosen.length });
  }

  return (
    <section className="flex flex-col gap-4" aria-label="Invite Friends">
      <FriendPicker
        friends={friends}
        picked={picked}
        members={props.members}
        onToggle={toggle}
        onClear={clear}
      />
      {inviting.kind === "Sent" ? (
        <p className="text-muted-foreground text-sm" role="status">
          Invited {friendsLabel(inviting.count)} to the room.
        </p>
      ) : null}
      {inviting.kind === "Failed" ? <ProblemText problem={inviting.problem} /> : null}
      <div className="flex justify-end gap-2">
        <Button type="button" variant="ghost" onClick={props.onDone}>
          Done
        </Button>
        <Button
          type="button"
          loading={inviting.kind === "Sending"}
          disabled={picked.size === 0}
          onClick={invite}
        >
          {picked.size === 0 ? "Invite" : `Invite ${friendsLabel(picked.size)}`}
        </Button>
      </div>
    </section>
  );
}

const bringIntoView = (element: HTMLElement | null) => element?.scrollIntoView({ block: "center" });

type Switching =
  | { readonly kind: "Idle" }
  | { readonly kind: "Prompt"; readonly user: HomeUser; readonly error: Problem | null }
  | { readonly kind: "Switching"; readonly user: HomeUser };

/** Every profile of the Plex Home, from which one is watching now. Nothing outside a Home. */
export function Profiles(props: {
  readonly users: readonly HomeUser[];
  readonly currentId: number;
  /** Resolves to why the switch was refused, if it was. */
  readonly onSwitch: (user: HomeUser, pin?: string) => Promise<Problem | undefined>;
}) {
  const [state, setState] = useState<Switching>({ kind: "Idle" });
  const [pin, setPin] = useState("");

  async function doSwitch(user: HomeUser, enteredPin?: string) {
    setState({ kind: "Switching", user });
    const error = await props.onSwitch(user, enteredPin);
    setState(error === undefined ? { kind: "Idle" } : { kind: "Prompt", user, error });
  }

  function submitPin(event: FormEvent) {
    event.preventDefault();
    if (state.kind !== "Prompt") return;
    void doSwitch(state.user, state.user.protected ? pin : undefined);
  }

  if (props.users.length <= 1) return null;

  return (
    <div className="flex flex-col gap-3">
      <div className="flex flex-wrap gap-2">
        {props.users.map((user) => {
          const current = user.id === props.currentId;
          return (
            <PersonChip
              key={user.id}
              name={HomeProfile.label(user)}
              avatar={PlexAvatar.httpsOnly(user.thumb)}
              pressed={current}
              disabled={current || state.kind === "Switching"}
              detail={user.protected ? "PIN" : undefined}
              onClick={() => {
                if (user.protected) {
                  setPin("");
                  setState({ kind: "Prompt", user, error: null });
                } else {
                  void doSwitch(user);
                }
              }}
            />
          );
        })}
      </div>

      {state.kind === "Prompt" ? (
        <form
          // It opens at the end of a page that may be longer than the window.
          ref={bringIntoView}
          onSubmit={submitPin}
          className="bg-card/60 flex flex-wrap items-center gap-2 rounded-xl border p-3"
        >
          <Lock className="text-muted-foreground size-4" />
          <span className="text-sm font-medium">{HomeProfile.label(state.user)} PIN</span>
          <Input
            type="password"
            inputMode="numeric"
            value={pin}
            onChange={(e) => setPin(e.target.value)}
            placeholder="4-digit PIN"
            autoFocus
            className="w-36"
            required
          />
          <Button type="submit" size="sm">
            Switch
          </Button>
          <Button
            type="button"
            variant="ghost"
            size="sm"
            onClick={() => setState({ kind: "Idle" })}
          >
            Cancel
          </Button>
          {state.error ? <ProblemText problem={state.error} className="w-full" /> : null}
        </form>
      ) : null}
    </div>
  );
}
