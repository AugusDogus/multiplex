import { Result } from "effect";
import {
  ChevronDown,
  ChevronUp,
  CloudOff,
  Command,
  LogOut,
  RotateCw,
  Server,
  Users,
} from "lucide-react";
import { type ReactNode, useEffect, useState } from "react";
import type { ServerChoice } from "../client/errors";
import type { HomeUser } from "../client/home";
import type { WebClient } from "../client/index";
import { Button } from "../components/ui/button";
import {
  Dialog,
  DialogDescription,
  DialogHeader,
  DialogPanel,
  DialogPopup,
  DialogTitle,
} from "../components/ui/dialog";
import { useOnline } from "../components/v1/OfflineBanner";
import { cn } from "../lib/utils";
import { Spinner } from "./Loading";
import { PageTitle } from "./PageTitle";
import type { Unreached } from "./openAccount";
import { ProfileRows, type SwitchProfile } from "./Profiles";
import type { Reaching } from "./reconnect";
import { runResult } from "./run";
import type { Lack } from "./serverWatch";

/** Whose sign-in is waiting and for which server, as far as this browser remembers. */
export type Waiting = { readonly user?: string | undefined; readonly server?: string | undefined };

const reasons: Record<Unreached["why"], string> = {
  Plex: "It says where your servers are, and it does not answer. Check this browser's network connection.",
  PlexError:
    "It says where your servers are, and it answers only with an error. It may work again soon.",
  Server: "It does not answer. It may be off, or on a network this browser cannot get to.",
  ServerError: "It answers, but only with an error. It may still be starting.",
  Refused:
    "It refuses this sign-in. Its owner may have removed your access, or it cannot check with plex.tv right now.",
  NoServers: "This Plex account has no server yet. Add or share one at plex.tv.",
};

/** The words every Multiplex app uses while a server does not answer. */
export const ReachWords = {
  title: (state: Reaching<Unreached>, waiting: Waiting) => {
    const server = state.failure?.server?.name ?? waiting.server ?? "your Plex server";
    if (state.failure === undefined) return `Waiting for ${server}`;
    switch (state.failure.why) {
      case "NoServers":
        return "No server to connect to";
      case "Plex":
      case "PlexError":
        return "Cannot reach plex.tv";
      default:
        return `Cannot reach ${server}`;
    }
  },
  reason: (state: Reaching<Unreached>) =>
    state.failure === undefined
      ? "It is taking a long time to answer."
      : reasons[state.failure.why],
  stillSignedIn: (waiting: Waiting) =>
    waiting.user === undefined
      ? "You are still signed in."
      : `You are still signed in as ${waiting.user}.`,
  /** Without any network there is nobody else to blame. */
  offline: "You are offline",
  /** What there is to see of a page meanwhile. */
  shown: (lacks: boolean) =>
    lacks
      ? "What is missing here comes as soon as it is back."
      : "You are seeing what was here last time.",
  next: (secondsLeft: number) => `Trying again in ${secondsLeft} s`,
} as const;

/** Another of the viewer's servers that answers, to offer in place of the one that does not. */
export const otherServer = (state: Reaching<Unreached>): ServerChoice | undefined =>
  state.failure?.servers?.find(
    (s) => s.reachable && s.machineIdentifier !== state.failure?.server?.machineIdentifier,
  );

function useSecondsLeft(atMs: number | undefined) {
  const [now, setNow] = useState(() => Date.now());
  useEffect(() => {
    if (atMs === undefined) return;
    setNow(Date.now());
    const timer = setInterval(() => setNow(Date.now()), 1000);
    return () => clearInterval(timer);
  }, [atMs]);
  return atMs === undefined ? 0 : Math.max(0, Math.ceil((atMs - now) / 1000));
}

function NextTry(props: { readonly state: Reaching<Unreached> }) {
  const { failure, next } = props.state;
  const left = useSecondsLeft(next.kind === "Waiting" ? next.atMs : undefined);
  if (next.kind === "Waiting") return <span className="tabular-nums">{ReachWords.next(left)}</span>;
  return (
    <span className="inline-flex items-center gap-2">
      <Spinner />
      {failure === undefined ? "Still trying" : "Trying again"}
    </span>
  );
}

export type ReachActions = {
  readonly onTryAgain: () => void;
  /** Opens another server; false when that one does not answer either. */
  readonly onOpenServer: (server: ServerChoice) => Promise<boolean>;
  readonly onSwitchProfile: SwitchProfile;
  /** While the viewer chooses, nothing may move away under them. */
  readonly onChoosing: (choosing: boolean) => void;
};

type Choosing =
  | { readonly kind: "Closed" }
  | { readonly kind: "Open"; readonly failed?: string | undefined }
  | { readonly kind: "Opening"; readonly server: ServerChoice };

const rowClass =
  "bg-card/60 hover:bg-accent/20 focus-visible:ring-ring flex w-full cursor-pointer items-center gap-2.5 rounded-xl border px-3 py-2.5 text-left text-sm outline-none focus-visible:ring-2 disabled:pointer-events-none";

/** What a banner offers: a page of a server that was only visited does not choose Home's. */
type BannerActions =
  | ({ readonly kind: "Home" } & ReachActions)
  | ({ readonly kind: "Page" } & Pick<ReachActions, "onTryAgain">);

/** Choose Server and the offer of one that answers, shared by the page and the banner. */
function useServerChoice(state: Reaching<Unreached>, actions: ReachActions) {
  const [choosing, setChoosing] = useState<Choosing>({ kind: "Closed" });
  const servers = state.failure?.servers ?? [];
  function show(next: Choosing) {
    setChoosing(next);
    actions.onChoosing(next.kind !== "Closed");
  }
  async function open(server: ServerChoice) {
    show({ kind: "Opening", server });
    if (!(await actions.onOpenServer(server)))
      show({ kind: "Open", failed: server.machineIdentifier });
  }
  const dialog = (
    <Dialog
      open={choosing.kind !== "Closed"}
      onOpenChange={(isOpen) => {
        if (!isOpen) show({ kind: "Closed" });
      }}
    >
      <DialogPopup className="max-w-md">
        <DialogHeader>
          <DialogTitle>Choose Server</DialogTitle>
          <DialogDescription>
            {servers.length === 0
              ? "plex.tv lists your servers, and it has not answered yet."
              : "The next start opens the one you choose, too."}
          </DialogDescription>
        </DialogHeader>
        <DialogPanel>
          <ul className="flex flex-col gap-2">
            {servers.map((server) => {
              const opening =
                choosing.kind === "Opening" &&
                choosing.server.machineIdentifier === server.machineIdentifier;
              const failed =
                choosing.kind === "Open" && choosing.failed === server.machineIdentifier;
              return (
                <li key={server.machineIdentifier}>
                  <button
                    type="button"
                    disabled={choosing.kind === "Opening"}
                    onClick={() => void open(server)}
                    className={rowClass}
                  >
                    <Server aria-hidden="true" className="text-muted-foreground size-4 shrink-0" />
                    <span className="min-w-0 flex-1">
                      <span className="block truncate font-medium">{server.name}</span>
                      <span className="text-muted-foreground block text-xs">
                        {failed
                          ? "That server is not reachable from here either."
                          : server.reachable
                            ? "Reachable"
                            : "Not reachable"}
                      </span>
                    </span>
                    {opening ? <Spinner label={`Connecting to ${server.name}`} /> : null}
                  </button>
                </li>
              );
            })}
          </ul>
        </DialogPanel>
      </DialogPopup>
    </Dialog>
  );
  return { dialog, open, choose: () => show({ kind: "Open" }) };
}

type Profiles = { readonly users: readonly HomeUser[]; readonly currentId: number };

/**
 * The profiles to switch to, and which one is signed in. plex.tv is asked once the card shows, and
 * again with each failed try until it has said.
 */
function useProfiles(client: WebClient, token: string, state: Reaching<Unreached>) {
  const [profiles, setProfiles] = useState<Profiles>();
  const { failure } = state;
  // A failure without the account's servers is plex.tv's own.
  const isPlexThere = failure === undefined ? state.slow : failure.servers !== undefined;
  const asks = isPlexThere && profiles === undefined;
  useEffect(() => {
    if (!asks) return;
    let cancelled = false;
    void Promise.all([
      runResult(client.home.users({ token })),
      runResult(client.signIn(token)),
    ]).then(([home, session]) => {
      if (cancelled || Result.isFailure(home) || Result.isFailure(session)) return;
      setProfiles({
        users: home.success.kind === "Home" ? home.success.users : [],
        currentId: session.success.user.id,
      });
    });
    return () => {
      cancelled = true;
    };
  }, [client, token, asks, failure]);
  return {
    profiles,
    canSwitch: isPlexThere && profiles !== undefined && profiles.users.length > 1,
  };
}

/** Switch Profile, with the list that the account menu has. */
function useProfileChoice(
  client: WebClient,
  token: string,
  state: Reaching<Unreached>,
  actions: ReachActions,
) {
  const [isOpen, setIsOpen] = useState(false);
  const { profiles, canSwitch } = useProfiles(client, token, state);
  function show(open: boolean) {
    setIsOpen(open);
    actions.onChoosing(open);
  }
  const dialog = (
    <Dialog open={isOpen} onOpenChange={show}>
      <DialogPopup className="max-w-md">
        <DialogHeader>
          <DialogTitle>Switch Profile</DialogTitle>
        </DialogHeader>
        <DialogPanel>
          <ul className="flex flex-col gap-2">
            <ProfileRows
              users={profiles?.users ?? []}
              currentId={profiles?.currentId}
              className={rowClass}
              onSwitch={actions.onSwitchProfile}
            />
          </ul>
        </DialogPanel>
      </DialogPopup>
    </Dialog>
  );
  return { dialog, choose: canSwitch ? () => show(true) : undefined };
}

function TryAgain(props: { readonly state: Reaching<Unreached>; readonly onTryAgain: () => void }) {
  return (
    <Button type="button" disabled={props.state.next.kind === "Trying"} onClick={props.onTryAgain}>
      <RotateCw aria-hidden="true" className="size-4" />
      Try Again
    </Button>
  );
}

/** What the viewer can do, in the same order on every platform. */
function Ways(props: {
  readonly state: Reaching<Unreached>;
  readonly offer: ServerChoice | undefined;
  readonly onOpen: (server: ServerChoice) => void;
  readonly onChoose: () => void;
  readonly onTryAgain: () => void;
  readonly children?: ReactNode;
}) {
  const { offer } = props;
  return (
    <>
      <TryAgain state={props.state} onTryAgain={props.onTryAgain} />
      {offer === undefined ? null : (
        <Button type="button" variant="outline" onClick={() => props.onOpen(offer)}>
          <Server aria-hidden="true" className="size-4" />
          <span className="truncate">Open {offer.name}</span>
        </Button>
      )}
      {/* plex.tv has said that there is none. */}
      {props.state.failure?.servers?.length === 0 ? null : (
        <Button type="button" variant="outline" onClick={props.onChoose}>
          <Server aria-hidden="true" className="size-4" />
          Choose Server
        </Button>
      )}
      {props.children}
    </>
  );
}

/** Signed in, but nothing to show yet: the page as a skeleton, then why it does not come. */
export function ReachPage(
  props: ReachActions & {
    readonly client: WebClient;
    readonly token: string;
    readonly state: Reaching<Unreached>;
    readonly waiting: Waiting;
    /** The app around a skeleton, for as long as there is nothing to say. */
    readonly shell: ReactNode;
    readonly onSignOut: () => void;
  },
) {
  const { state, waiting } = props;
  const { dialog, open, choose } = useServerChoice(state, props);
  const profiles = useProfileChoice(props.client, props.token, state, props);
  if (state.failure === undefined && !state.slow) return props.shell;
  const offer = otherServer(state);
  return (
    <main
      data-screen="reach"
      className="bg-background flex min-h-svh flex-col items-center justify-center p-6 md:p-10"
    >
      <PageTitle name={ReachWords.title(state, waiting)} />
      <section className="frost shadow-glass flex w-full max-w-md flex-col gap-6 rounded-2xl border bg-(--glass-card) p-6 text-center sm:p-8">
        <div className="bg-primary/10 text-primary flex size-12 items-center justify-center self-center rounded-xl">
          <Command aria-hidden="true" className="size-6" />
        </div>
        <div className="flex flex-col gap-2">
          <h1 role="alert" className="text-xl font-bold tracking-tight text-balance">
            {ReachWords.title(state, waiting)}
          </h1>
          <p className="text-muted-foreground text-sm text-pretty">
            {ReachWords.reason(state)} {ReachWords.stillSignedIn(waiting)}
          </p>
          {offer === undefined ? null : (
            <p className="text-muted-foreground text-sm text-pretty">{offer.name} answers.</p>
          )}
          <p className="text-muted-foreground flex min-h-5 items-center justify-center text-sm">
            <NextTry state={state} />
          </p>
        </div>
        <div className="flex flex-col gap-2">
          <Ways
            state={state}
            offer={offer}
            onOpen={(server) => void open(server)}
            onChoose={choose}
            onTryAgain={props.onTryAgain}
          >
            {profiles.choose === undefined ? null : (
              <Button type="button" variant="outline" onClick={profiles.choose}>
                <Users aria-hidden="true" className="size-4" />
                Switch Profile
              </Button>
            )}
            <Button type="button" variant="ghost" onClick={props.onSignOut}>
              <LogOut aria-hidden="true" className="size-4" />
              Sign Out
            </Button>
          </Ways>
        </div>
      </section>
      {dialog}
      {profiles.dialog}
    </main>
  );
}

/**
 * Over whatever page is open, or in the middle of it when the page has nothing to show. Signing out
 * and other profiles are in the account menu.
 */
export function ReachBanner(props: {
  readonly state: Reaching<Unreached>;
  readonly waiting: Waiting;
  /** What of the page is missing; without it, all of it is there from last time. */
  readonly lacks: Lack | undefined;
  readonly actions: BannerActions;
}) {
  const { state, waiting, actions } = props;
  const [isFolded, setFolded] = useState(false);
  const online = useOnline();
  if (state.failure === undefined && !state.slow) return null;
  const isAlone = props.lacks === "All";
  const isOpen = isAlone || !isFolded;
  const title = online ? ReachWords.title(state, waiting) : ReachWords.offline;
  const shown = ReachWords.shown(props.lacks !== undefined);
  return (
    <div
      data-reach=""
      className={
        isAlone
          ? "flex flex-1 flex-col items-center justify-center gap-6 px-6 pt-10 pb-28 text-center text-sm md:pb-10"
          : "bg-popover text-popover-foreground flex flex-col gap-3 rounded-xl border py-2 pr-2 pl-4 text-sm"
      }
    >
      <div className={cn("flex flex-col", isAlone ? "max-w-md items-center gap-2" : "gap-0.5")}>
        <div className="flex items-center gap-2">
          {isAlone ? null : (
            <CloudOff aria-hidden="true" className="text-warning size-4 shrink-0" />
          )}
          <span
            role="alert"
            className={
              isAlone
                ? "text-xl font-semibold tracking-tight text-balance"
                : "min-w-0 flex-1 font-medium"
            }
          >
            {title}
          </span>
          {isAlone ? null : (
            <Button
              type="button"
              variant="ghost"
              size="icon"
              aria-expanded={isOpen}
              aria-label={isOpen ? "Show less" : "Show more"}
              onClick={() => setFolded(isOpen)}
            >
              {isOpen ? <ChevronDown /> : <ChevronUp />}
            </Button>
          )}
        </div>
        {isOpen ? (
          <span className="text-muted-foreground pr-2 text-pretty">
            {online ? `${ReachWords.reason(state)} ${shown}` : shown}
          </span>
        ) : null}
        {/* The network tells by itself when it is back. */}
        {isOpen && online ? (
          <span className="text-muted-foreground">
            <NextTry state={state} />
          </span>
        ) : null}
      </div>
      {isOpen && online ? (
        <div className={cn("flex flex-wrap gap-2", isAlone ? "justify-center" : "pb-1")}>
          {actions.kind === "Home" ? (
            <BannerWays state={state} actions={actions} />
          ) : (
            <TryAgain state={state} onTryAgain={actions.onTryAgain} />
          )}
        </div>
      ) : null}
    </div>
  );
}

function BannerWays(props: {
  readonly state: Reaching<Unreached>;
  readonly actions: ReachActions;
}) {
  const { state, actions } = props;
  const { dialog, open, choose } = useServerChoice(state, actions);
  return (
    <>
      <Ways
        state={state}
        offer={otherServer(state)}
        onOpen={(server) => void open(server)}
        onChoose={choose}
        onTryAgain={actions.onTryAgain}
      />
      {dialog}
    </>
  );
}
