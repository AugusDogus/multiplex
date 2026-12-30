import { useCallback, useEffect, useState } from "react";
import { PlexSignIn } from "../app/plexPin";
import type { Problem } from "../client/problem";
import { FrontDoor } from "./FrontDoor";

type SignIn =
  | { readonly kind: "Idle"; readonly problem?: Problem | undefined }
  | { readonly kind: "Leaving" };

/** The front door, before there is an app. Behind it the app loads, for the way back from Plex. */
export function Front() {
  const [signIn, setSignIn] = useState<SignIn>({ kind: "Idle" });
  useEffect(() => PlexSignIn.watchBack(() => setSignIn({ kind: "Idle" })), []);
  // After what the visitor came to see. If it fails, the page they come back to loads it.
  const loadBehind = useCallback(() => void import("../app/start").catch(() => {}), []);

  async function leave() {
    if (signIn.kind === "Leaving") return;
    setSignIn({ kind: "Leaving" });
    const problem = await PlexSignIn.go();
    if (problem !== undefined) setSignIn({ kind: "Idle", problem });
  }

  return (
    <FrontDoor
      error={signIn.kind === "Idle" ? signIn.problem : undefined}
      signingIn={signIn.kind === "Leaving"}
      onSignIn={() => void leave()}
      onSignInLikely={PlexSignIn.prefetch}
      onFirstView={loadBehind}
    />
  );
}
