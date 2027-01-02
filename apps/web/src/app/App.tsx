import { useState } from "react";
import { Endpoints } from "../client/config";
import { Problem } from "../client/problem";
import { LoginForm } from "../components/v1/LoginForm";
import { ReachPage } from "./Reach";
import { EmulatorSwitch } from "./emulatorSwitch";
import type { Route } from "./router";
import { Storage } from "./storage";
import { useNotice } from "./useNotice";
import { useAccount } from "./account";
import { currentRoute } from "./addressBar";
import { makeClient, waitingFor } from "./firstScreen";
import { usePage } from "./page";
import { Linking } from "./Linking";
import { LoadingShell } from "./LoadingShell";
import { KeptImages } from "./serverImages";
import { SignedIn } from "./SignedIn";
import { useSignOut } from "./SignOut";
import { FrontDoor } from "../site/FrontDoor";

export function App() {
  const page = usePage();
  const notices = useNotice();
  const account = useAccount(page, notices);
  const signOut = useSignOut(account.signOut);
  const { screen } = account;

  if (screen.kind === "Connect") {
    const wanted = currentRoute();
    return (
      <Connect
        error={screen.error}
        busy={account.signingIn}
        wanted={wanted}
        emulatorOrigin={EmulatorSwitch.offered(window.location.search)}
        onLive={() => account.signIn(Endpoints.live())}
        onEmulator={(o) => account.signIn(Endpoints.emulator(o))}
      />
    );
  }

  if (screen.kind === "Reaching") {
    const { client, token } = screen;
    const remembered = Storage.remembered();
    const waiting = waitingFor(remembered);
    return (
      <>
        <ReachPage
          // Another profile starts with nothing open.
          key={token}
          client={client}
          token={token}
          state={screen.state}
          waiting={waiting}
          shell={
            <LoadingShell
              client={client}
              page={page}
              user={remembered}
              serverName={waiting.server}
              onMoved={() => account.followAddress(client, token)}
              onSignOut={signOut.ask}
            />
          }
          {...account.reachActions(client, token)}
          onSignOut={signOut.ask}
        />
        {signOut.dialog}
      </>
    );
  }

  if (screen.kind === "Returning")
    return (
      <>
        <LoadingShell
          client={makeClient(Endpoints.live())}
          page={page}
          user={undefined}
          serverName={undefined}
          onSignOut={signOut.ask}
        />
        {signOut.dialog}
      </>
    );

  if (screen.kind === "Linking")
    return (
      <Linking
        screen={screen}
        problem={notices.problem}
        onRefused={(problem) => notices.say("Open", problem)}
        onCancel={account.cancelSignIn}
      />
    );

  return (
    <KeptImages client={screen.ready.client}>
      <SignedIn
        // Another profile starts with nothing of this one.
        key={screen.ready.session.token}
        ready={screen.ready}
        freshness={screen.freshness}
        account={account}
        page={page}
        notices={notices}
        onSignOut={signOut.ask}
      />
      {signOut.dialog}
    </KeptImages>
  );
}

/** What people send each other a link to, besides a room. */
const linkedTo: ReadonlySet<Route["kind"]> = new Set(["Item", "Watch", "Collection", "Person"]);

export function Connect(props: {
  readonly error: Problem | null;
  readonly busy?: boolean | undefined;
  /** Where the visitor was going. A link to something opens its own sign-in, not the front door. */
  readonly wanted: Route | undefined;
  readonly emulatorOrigin?: string | undefined;
  readonly onLive: () => void;
  readonly onEmulator: (origin: string) => void;
}) {
  const [invalid, setInvalid] = useState<Problem | null>(null);
  function handleEmulator(origin: string) {
    const local = EmulatorSwitch.local(origin);
    if (local === undefined) {
      setInvalid(
        Problem.say(
          `The emulator has to run on this computer. Use the form ${EmulatorSwitch.defaultOrigin}.`,
        ),
      );
      return;
    }
    setInvalid(null);
    props.onEmulator(local);
  }
  const errorText = invalid ?? props.error ?? undefined;
  const { wanted } = props;
  if (wanted?.kind === "Home" && props.emulatorOrigin === undefined)
    return <FrontDoor error={errorText} signingIn={props.busy === true} onSignIn={props.onLive} />;
  const sent =
    wanted?.kind === "Room"
      ? "Sign in to open the Watch Together room."
      : wanted !== undefined && linkedTo.has(wanted.kind)
        ? "Sign in to open what this link leads to."
        : null;
  return (
    <div className="relative">
      {sent === null ? null : (
        <div
          role="status"
          className="fixed inset-x-0 top-4 z-10 mx-auto w-fit rounded-full border bg-card/90 px-4 py-1.5 text-xs shadow-sm backdrop-blur-sm"
        >
          {sent}
        </div>
      )}
      <LoginForm
        defaultEmulatorOrigin={props.emulatorOrigin ?? EmulatorSwitch.defaultOrigin}
        showEmulator={props.emulatorOrigin !== undefined}
        error={errorText}
        signingIn={props.busy === true}
        onPlexSignIn={props.onLive}
        onEmulatorConnect={handleEmulator}
      />
    </div>
  );
}
