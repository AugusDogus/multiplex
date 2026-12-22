import { Result } from "effect";
import { Check, Lock, UserPlus, Users } from "lucide-react";
import { type FormEvent, useEffect, useState } from "react";
import type { Session } from "../client/auth";
import { Avatar as PlexAvatar, type Friend, Friends, type HomeUser } from "../client/home";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { Avatar, AvatarFallback, AvatarImage } from "../components/ui/avatar";
import { Button } from "../components/ui/button";
import { Input } from "../components/ui/input";
import { cn } from "../lib/utils";
import { ListSkelly } from "./Loading";
import { describe, runResult } from "./run";

export type Load<A> =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly message: string }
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
          : { kind: "Failed", message: describe(result.failure) },
      );
    });
    return () => {
      cancelled = true;
    };
  }, [client, session]);
  return friends;
}

function FriendPicker(props: {
  readonly friends: readonly Friend[];
  readonly picked: ReadonlySet<number>;
  readonly onToggle: (id: number) => void;
}) {
  return (
    <div className="flex flex-wrap gap-2" role="group" aria-label="Friends to invite">
      {props.friends.map((friend) => (
        <PersonChip
          key={friend.id}
          name={friend.title}
          avatar={Friends.avatar(friend)}
          pressed={props.picked.has(friend.id)}
          onClick={() => props.onToggle(friend.id)}
        />
      ))}
    </div>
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
        "focus-visible:ring-ring inline-flex cursor-pointer items-center gap-2 rounded-full border py-1.5 pr-3 pl-1.5 text-sm transition-colors outline-none focus-visible:ring-2 disabled:opacity-60",
        props.pressed
          ? "border-primary bg-primary text-primary-foreground"
          : "border-border bg-secondary/60 text-foreground hover:bg-accent",
      )}
    >
      <Avatar className="size-6">
        {props.avatar ? <AvatarImage src={props.avatar} alt={props.name} /> : null}
        <AvatarFallback className="text-xs">{props.name.slice(0, 1).toUpperCase()}</AvatarFallback>
      </Avatar>
      <span className="font-medium">{props.name}</span>
      {props.detail ? <span className="text-xs opacity-75">{props.detail}</span> : null}
      {props.pressed ? <Check className="size-3.5" /> : null}
    </button>
  );
}

export function Invite(props: {
  readonly client: WebClient;
  readonly session: Session;
  readonly item: MediaItem;
  readonly onStart: (users: readonly number[]) => Promise<void>;
}) {
  const friends = useFriends(props.client, props.session);
  return <InviteForm item={props.item} friends={friends} onStart={props.onStart} />;
}

export function InviteForm(props: {
  readonly item: MediaItem;
  readonly friends: Load<readonly Friend[]>;
  readonly onStart: (users: readonly number[]) => Promise<void>;
}) {
  const { friends } = props;
  const { picked, toggle } = usePicked();
  const [starting, setStarting] = useState(false);

  return (
    <div className="flex flex-col gap-5">
      <p className="text-muted-foreground line-clamp-2 text-sm">
        Invite friends to watch <strong className="text-foreground">{props.item.title}</strong> with
        you.
      </p>
      {friends.kind === "Loading" ? (
        <ListSkelly name="multiplex-friends" count={3} label="Loading Plex friends" />
      ) : friends.kind === "Failed" ? (
        <p className="text-destructive text-sm" role="alert">
          {friends.message} The room can still start with just you.
        </p>
      ) : friends.value.length === 0 ? (
        <p className="text-muted-foreground text-sm">
          No Plex friends to invite yet. {addFriendsHint}
        </p>
      ) : (
        <FriendPicker friends={friends.value} picked={picked} onToggle={toggle} />
      )}
      <div className="flex justify-end gap-2">
        <Button
          type="button"
          size="lg"
          loading={starting}
          onClick={async () => {
            setStarting(true);
            await props.onStart([...picked]);
            setStarting(false);
          }}
        >
          <Users />
          {picked.size === 0 ? "Start room" : `Start room with ${friendsLabel(picked.size)}`}
        </Button>
      </div>
    </div>
  );
}

type Inviting =
  | { readonly kind: "Picking" }
  | { readonly kind: "Sending" }
  | { readonly kind: "Sent"; readonly count: number }
  | { readonly kind: "Failed"; readonly message: string };

export function InviteFriends(props: {
  readonly client: WebClient;
  readonly session: Session;
  readonly roomId: string;
  readonly members: ReadonlySet<number>;
  readonly onInvited: (users: readonly number[]) => void;
  readonly onDone: () => void;
}) {
  const friends = useFriends(props.client, props.session);
  return <InviteFriendsForm {...props} friends={friends} />;
}

export function InviteFriendsForm(props: {
  readonly client: WebClient;
  readonly session: Session;
  readonly roomId: string;
  readonly members: ReadonlySet<number>;
  readonly friends: Load<readonly Friend[]>;
  readonly onInvited: (users: readonly number[]) => void;
  readonly onDone: () => void;
}) {
  const { client, session, friends } = props;
  const { picked, toggle, clear } = usePicked();
  const [inviting, setInviting] = useState<Inviting>({ kind: "Picking" });
  const open =
    friends.kind === "Loaded" ? friends.value.filter((f) => !props.members.has(f.id)) : [];

  async function invite() {
    const users = [...picked];
    setInviting({ kind: "Sending" });
    const result = await runResult(client.rooms.invite(session, props.roomId, users));
    if (Result.isFailure(result))
      return setInviting({
        kind: "Failed",
        message: `${describe(result.failure)} Nobody new was invited; pick again to retry.`,
      });
    clear();
    props.onInvited(users);
    setInviting({ kind: "Sent", count: users.length });
  }

  return (
    <section
      className="frost shadow-glass mx-auto flex w-full max-w-4xl flex-col gap-4 rounded-2xl border bg-(--glass-card) p-6"
      aria-label="Invite friends"
    >
      <h2 className="text-lg font-semibold">Invite friends</h2>
      {friends.kind === "Loading" ? (
        <ListSkelly name="multiplex-friends" count={3} label="Loading Plex friends" />
      ) : friends.kind === "Failed" ? (
        <p className="text-destructive text-sm" role="alert">
          {friends.message}
        </p>
      ) : friends.value.length === 0 ? (
        <p className="text-muted-foreground text-sm">
          No Plex friends to invite yet. {addFriendsHint}
        </p>
      ) : open.length === 0 ? (
        <p className="text-muted-foreground text-sm">
          Everyone on your Plex friends list is already in this room.
        </p>
      ) : (
        <FriendPicker friends={open} picked={picked} onToggle={toggle} />
      )}
      {inviting.kind === "Sent" ? (
        <p className="text-muted-foreground text-sm" role="status">
          Invited {friendsLabel(inviting.count)} to the room.
        </p>
      ) : null}
      {inviting.kind === "Failed" ? (
        <p className="text-destructive text-sm" role="alert">
          {inviting.message}
        </p>
      ) : null}
      <div className="flex items-center gap-2">
        <Button
          type="button"
          loading={inviting.kind === "Sending"}
          disabled={picked.size === 0}
          onClick={invite}
        >
          <UserPlus />
          {picked.size === 0 ? "Invite" : `Invite ${friendsLabel(picked.size)}`}
        </Button>
        <Button type="button" variant="ghost" onClick={props.onDone}>
          Done
        </Button>
      </div>
    </section>
  );
}

type Switching =
  | { readonly kind: "Idle" }
  | { readonly kind: "Prompt"; readonly user: HomeUser; readonly error: string | null }
  | { readonly kind: "Switching"; readonly user: HomeUser };

export function Profiles(props: {
  readonly client: WebClient;
  readonly session: Session;
  readonly onSwitched: (token: string) => void;
}) {
  const { client, session } = props;
  const [users, setUsers] = useState<Load<readonly HomeUser[]>>({ kind: "Loading" });
  const [state, setState] = useState<Switching>({ kind: "Idle" });
  const [pin, setPin] = useState("");

  useEffect(() => {
    let cancelled = false;
    setUsers({ kind: "Loading" });
    runResult(client.home.users(session)).then((result) => {
      if (cancelled) return;
      setUsers(
        Result.isSuccess(result)
          ? {
              kind: "Loaded",
              value: result.success.kind === "Home" ? result.success.users : [],
            }
          : { kind: "Failed", message: describe(result.failure) },
      );
    });
    return () => {
      cancelled = true;
    };
  }, [client, session]);

  async function doSwitch(user: HomeUser, enteredPin?: string) {
    setState({ kind: "Switching", user });
    const result = await runResult(client.home.switchUser(session, user, enteredPin));
    if (Result.isSuccess(result)) {
      props.onSwitched(result.success);
      return;
    }
    setState({ kind: "Prompt", user, error: describe(result.failure) });
  }

  function submitPin(event: FormEvent) {
    event.preventDefault();
    if (state.kind !== "Prompt") return;
    void doSwitch(state.user, pin);
  }

  if (users.kind === "Loading")
    return <ListSkelly name="multiplex-profiles" count={2} label="Loading Plex Home profiles" />;
  if (users.kind === "Failed")
    return (
      <p className="text-destructive text-sm" role="alert">
        {users.message}
      </p>
    );
  if (users.value.length <= 1) return null;

  return (
    <div className="flex flex-col gap-3">
      <div className="flex flex-wrap gap-2">
        {users.value.map((user) => {
          const current = user.id === session.user.id;
          return (
            <PersonChip
              key={user.id}
              name={user.title}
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
          onSubmit={submitPin}
          className="bg-card/60 flex flex-wrap items-center gap-2 rounded-xl border p-3"
        >
          <Lock className="text-muted-foreground size-4" />
          <span className="text-sm font-medium">{state.user.title} PIN</span>
          <Input
            type="password"
            inputMode="numeric"
            value={pin}
            onChange={(e) => setPin(e.target.value)}
            placeholder="4-digit PIN"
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
          {state.error ? (
            <p className="text-destructive w-full text-xs" role="alert">
              {state.error}
            </p>
          ) : null}
        </form>
      ) : null}
    </div>
  );
}
