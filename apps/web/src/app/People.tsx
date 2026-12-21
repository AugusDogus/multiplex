import { Result } from "effect";
import { type FormEvent, useEffect, useState } from "react";
import type { Session } from "../client/auth";
import { HomePinRejected } from "../client/errors";
import { Avatar, type Friend, Friends, Home, type HomeUser, type PlexHome } from "../client/home";
import type { WebClient } from "../client/index";
import type { MediaItem } from "../client/library";
import { describe, runResult } from "./run";

export type Load<A> =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly message: string }
  | { readonly kind: "Loaded"; readonly value: A };

/** What to say when the account has nobody on Plex to invite. */
const addFriendsHint = "Add Plex friends at plex.tv to invite them to Watch Together.";

/** The account's Plex friends, loaded once per sign-in. */
function useFriends(client: WebClient, session: Session) {
  const [friends, setFriends] = useState<Load<readonly Friend[]>>({ kind: "Loading" });
  useEffect(() => {
    let cancelled = false;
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

/** Friends as toggle chips; `picked` holds their Plex user IDs. */
function FriendPicker(props: {
  readonly friends: readonly Friend[];
  readonly picked: ReadonlySet<number>;
  readonly onToggle: (id: number) => void;
}) {
  return (
    <div className="web-chips" role="group" aria-label="Friends to invite">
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

/** A set of picked IDs and how to flip one. */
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

/** A person as a pill: avatar (or initial) and name. Toggle chips use `aria-pressed`. */
function PersonChip(props: {
  readonly name: string;
  readonly avatar: string | undefined;
  readonly pressed?: boolean;
  readonly disabled?: boolean;
  readonly detail?: string;
  readonly onClick: () => void;
}) {
  return (
    <button
      type="button"
      className="web-chip"
      {...(props.pressed === undefined ? {} : { "aria-pressed": props.pressed })}
      disabled={props.disabled === true}
      onClick={props.onClick}
    >
      {props.avatar ? (
        <img className="web-chip__avatar" src={props.avatar} alt="" loading="lazy" />
      ) : (
        <span className="web-chip__avatar" aria-hidden="true">
          {props.name.slice(0, 1).toUpperCase()}
        </span>
      )}
      <span>{props.name}</span>
      {props.detail ? <span className="web-muted">{props.detail}</span> : null}
    </button>
  );
}

/**
 * Room creation: pick Plex friends by name and avatar, then start. Friends that cannot be listed
 * never block the room; it can always start with nobody invited, and invite friends later.
 */
export function Invite(props: {
  readonly client: WebClient;
  readonly session: Session;
  readonly item: MediaItem;
  readonly onStart: (users: readonly number[]) => Promise<void>;
}) {
  const friends = useFriends(props.client, props.session);
  return <InviteForm item={props.item} friends={friends} onStart={props.onStart} />;
}

/** {@link Invite} once the friends list is known (or known to be unavailable). */
export function InviteForm(props: {
  readonly item: MediaItem;
  readonly friends: Load<readonly Friend[]>;
  readonly onStart: (users: readonly number[]) => Promise<void>;
}) {
  const { friends } = props;
  const { picked, toggle } = usePicked();
  const [starting, setStarting] = useState(false);

  return (
    <>
      <p className="web-muted">
        Invite friends to watch <strong>{props.item.title}</strong> with you.
      </p>
      {friends.kind === "Loading" ? (
        <p className="web-muted" role="status">
          Loading your Plex friends…
        </p>
      ) : friends.kind === "Failed" ? (
        <p className="web-notice" role="alert">
          {friends.message} The room can still start with just you.
        </p>
      ) : friends.value.length === 0 ? (
        <p className="web-muted">No Plex friends to invite yet. {addFriendsHint}</p>
      ) : (
        <FriendPicker friends={friends.value} picked={picked} onToggle={toggle} />
      )}
      <div className="web-actions">
        <button
          type="button"
          className="mpx-button"
          data-variant="primary"
          disabled={starting}
          onClick={async () => {
            setStarting(true);
            await props.onStart([...picked]);
            setStarting(false);
          }}
        >
          {starting
            ? "Starting…"
            : picked.size === 0
              ? "Start room"
              : `Start room with ${friendsLabel(picked.size)}`}
        </button>
      </div>
    </>
  );
}

type Inviting =
  | { readonly kind: "Picking" }
  | { readonly kind: "Sending" }
  | { readonly kind: "Sent"; readonly count: number }
  | { readonly kind: "Failed"; readonly message: string };

/**
 * In-room invites: the host picks more Plex friends and Watch Together adds them to the room
 * (`POST /rooms/{id}/invite`). Friends already in the room are not offered again.
 */
export function InviteFriends(props: {
  readonly client: WebClient;
  readonly session: Session;
  readonly roomId: string;
  /** Plex user IDs already in the room, the host included. */
  readonly members: ReadonlySet<number>;
  readonly onInvited: (users: readonly number[]) => void;
  readonly onDone: () => void;
}) {
  const friends = useFriends(props.client, props.session);
  return <InviteFriendsForm {...props} friends={friends} />;
}

/** {@link InviteFriends} once the friends list is known (or known to be unavailable). */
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
    <section className="web-field" aria-label="Invite friends">
      {friends.kind === "Loading" ? (
        <p className="web-muted" role="status">
          Loading your Plex friends…
        </p>
      ) : friends.kind === "Failed" ? (
        <p className="web-notice" role="alert">
          {friends.message} Nobody new was invited.
        </p>
      ) : friends.value.length === 0 ? (
        <p className="web-muted">{addFriendsHint}</p>
      ) : open.length === 0 ? (
        <p className="web-muted">Every Plex friend is already in this room.</p>
      ) : (
        <FriendPicker friends={open} picked={picked} onToggle={toggle} />
      )}
      {inviting.kind === "Sent" ? (
        <p className="web-muted" role="status">
          Invited {friendsLabel(inviting.count)}. They can open this room from Watch Together.
        </p>
      ) : null}
      {inviting.kind === "Failed" ? (
        <p className="web-notice" role="alert">
          {inviting.message}
        </p>
      ) : null}
      <div className="web-actions">
        <button
          type="button"
          className="mpx-button"
          data-variant="primary"
          disabled={picked.size === 0 || inviting.kind === "Sending"}
          onClick={invite}
        >
          {inviting.kind === "Sending"
            ? "Inviting…"
            : picked.size === 0
              ? "Invite"
              : `Invite ${friendsLabel(picked.size)}`}
        </button>
        <button type="button" className="mpx-button" data-variant="ghost" onClick={props.onDone}>
          Done
        </button>
      </div>
    </section>
  );
}

type Switching =
  | { readonly kind: "Idle" }
  | { readonly kind: "Pin"; readonly user: HomeUser; readonly error: string | null }
  | { readonly kind: "Switching"; readonly user: HomeUser }
  | { readonly kind: "Failed"; readonly message: string };

/**
 * Plex Home profile switcher for the settings sheet. Protected profiles ask for their PIN; a
 * successful switch hands the profile's token to `onSwitched`, which signs in again with it.
 */
export function Profiles(props: {
  readonly client: WebClient;
  readonly session: Session;
  readonly onSwitched: (token: string) => void;
}) {
  const { client, session } = props;
  const [home, setHome] = useState<Load<PlexHome>>({ kind: "Loading" });
  const [switching, setSwitching] = useState<Switching>({ kind: "Idle" });
  const [pin, setPin] = useState("");
  useEffect(() => {
    let cancelled = false;
    runResult(client.home.users(session)).then((result) => {
      if (cancelled) return;
      setHome(
        Result.isSuccess(result)
          ? { kind: "Loaded", value: result.success }
          : { kind: "Failed", message: describe(result.failure) },
      );
    });
    return () => {
      cancelled = true;
    };
  }, [client, session]);

  async function switchTo(user: HomeUser, withPin?: string) {
    setSwitching({ kind: "Switching", user });
    const result = await runResult(client.home.switchUser(session, user, withPin));
    if (Result.isSuccess(result)) return props.onSwitched(result.success);
    const message = describe(result.failure);
    setSwitching(
      result.failure instanceof HomePinRejected
        ? { kind: "Pin", user, error: message }
        : { kind: "Failed", message },
    );
  }

  function choose(user: HomeUser) {
    setPin("");
    if (user.protected === true) setSwitching({ kind: "Pin", user, error: null });
    else void switchTo(user);
  }

  function submitPin(event: FormEvent, user: HomeUser) {
    event.preventDefault();
    if (pin.trim() !== "") void switchTo(user, pin.trim());
  }

  if (home.kind === "Loading")
    return (
      <p className="web-muted" role="status">
        Loading Plex Home profiles…
      </p>
    );
  if (home.kind === "Failed")
    return (
      <p className="web-notice" role="alert">
        Plex Home profiles could not be loaded: {home.message}
      </p>
    );
  if (home.value.kind === "NoHome" || home.value.users.length < 2)
    return <p className="web-muted">This account has no other Plex Home profiles.</p>;

  return (
    <fieldset className="web-field">
      <legend>Profiles · {home.value.name}</legend>
      <div className="web-chips" role="group" aria-label="Plex Home profiles">
        {home.value.users.map((user) => {
          const current = user.uuid === session.user.uuid;
          return (
            <PersonChip
              key={user.uuid}
              name={Home.label(user)}
              avatar={Avatar.httpsOnly(user.thumb)}
              pressed={current}
              disabled={current || switching.kind === "Switching"}
              {...(current
                ? { detail: "Current" }
                : user.protected === true
                  ? { detail: "PIN" }
                  : {})}
              onClick={() => choose(user)}
            />
          );
        })}
      </div>
      {switching.kind === "Pin" ? (
        <form className="web-row" onSubmit={(event) => submitPin(event, switching.user)}>
          <input
            className="mpx-input"
            value={pin}
            onChange={(e) => setPin(e.target.value)}
            inputMode="numeric"
            autoComplete="off"
            maxLength={4}
            aria-label={`PIN for ${Home.label(switching.user)}`}
            placeholder="PIN"
          />
          <button
            type="submit"
            className="mpx-button"
            data-variant="primary"
            disabled={!pin.trim()}
          >
            Switch
          </button>
          <button
            type="button"
            className="mpx-button"
            data-variant="ghost"
            onClick={() => setSwitching({ kind: "Idle" })}
          >
            Cancel
          </button>
        </form>
      ) : null}
      {switching.kind === "Pin" && switching.error ? (
        <p className="web-notice" role="alert">
          {switching.error}
        </p>
      ) : null}
      {switching.kind === "Switching" ? (
        <p className="web-muted" role="status">
          Switching to {Home.label(switching.user)}…
        </p>
      ) : null}
      {switching.kind === "Failed" ? (
        <p className="web-notice" role="alert">
          {switching.message}
        </p>
      ) : null}
    </fieldset>
  );
}
