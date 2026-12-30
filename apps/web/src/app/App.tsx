import { useEffect, useState } from "react";
import { Endpoints } from "../client/config";
import { Problem } from "../client/problem";
import { LoginForm } from "../components/v1/LoginForm";
import { ReachPage } from "./Reach";
import { EmulatorSwitch } from "./emulatorSwitch";
import { Route } from "./router";
import { Storage } from "./storage";
import { useNotice } from "./useNotice";
import { useAccount } from "./account";
import { currentRoute, write } from "./addressBar";
import { waitingFor } from "./firstScreen";
import { unknownPage } from "./linkProblems";
import { usePage } from "./page";
import { Linking } from "./Linking";
import { LoadingShell } from "./LoadingShell";
import { KeptImages } from "./serverImages";
import { SignedIn } from "./SignedIn";

export function App() {
  const page = usePage();
  const [unknownAddress] = useState(() => currentRoute() === undefined);
  const notices = useNotice(unknownAddress ? { topic: "Address", problem: unknownPage } : null);
  const account = useAccount(page, notices);
  const { screen } = account;

  // An unknown address falls back to Home instead of rendering a page that does not exist.
  useEffect(() => {
    if (currentRoute() === undefined) write(Route.home, "replace");
  }, []);

  if (screen.kind === "Connect") {
    const wanted = currentRoute();
    return (
      <Connect
        error={screen.error}
        busy={account.signingIn}
        toRoom={wanted?.kind === "Room"}
        emulatorOrigin={EmulatorSwitch.offered(window.location.search)}
        onLive={() => account.signIn(Endpoints.live())}
        onEmulator={(o) => account.signIn(Endpoints.emulator(o))}
      />
    );
  }

  if (screen.kind === "Reaching") {
    const { client, token } = screen;
    return (
      <ReachPage
        state={screen.state}
        waiting={waitingFor(Storage.remembered())}
        route={currentRoute()}
        {...account.reachActions(client, token)}
        onSignOut={account.signOut}
      />
    );
  }

  if (screen.kind === "Returning") return <LoadingShell route={currentRoute()} />;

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
        ready={screen.ready}
        freshness={screen.freshness}
        account={account}
        page={page}
        notices={notices}
      />
    </KeptImages>
  );
}

export function Connect(props: {
  readonly error: Problem | null;
  readonly busy?: boolean | undefined;
  /** Signing in leads on to a Watch Together room, from its link. */
  readonly toRoom: boolean;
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
  return (
    <div className="relative">
      {props.toRoom ? (
        <div
          role="status"
          className="fixed inset-x-0 top-4 z-10 mx-auto w-fit rounded-full border bg-card/90 px-4 py-1.5 text-xs shadow-sm backdrop-blur-sm"
        >
          Sign in to open the Watch Together room.
        </div>
      ) : null}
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
