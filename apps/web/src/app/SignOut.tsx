/** Signing out asks first. */
import { type ReactNode, useState } from "react";
import { Confirm } from "../components/v1/Confirm";
import { Storage } from "./storage";

/** The one thing that is nowhere else. Nobody has to read about the rest. */
const lost =
  "Where you stopped while your server was away is not saved there yet, and will be lost.";

export function useSignOut(signOut: () => void): {
  readonly ask: () => void;
  readonly dialog: ReactNode;
} {
  const [isAsked, setAsked] = useState(false);
  return {
    ask: () => setAsked(true),
    dialog: isAsked ? (
      <Confirm
        title="Sign out of Multiplex?"
        text={Storage.unsentPlaces() === null ? undefined : lost}
        action="Sign Out"
        onConfirm={signOut}
        onClose={() => setAsked(false)}
      />
    ) : null,
  };
}
