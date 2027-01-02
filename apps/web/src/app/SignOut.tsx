/** Signing out asks first, and says what this browser forgets and what it keeps. */
import { type ReactNode, useState } from "react";
import { Confirm } from "../components/v1/Confirm";
import { Storage } from "./storage";

const forgotten =
  "This browser forgets your sign-in, your recent searches and what it kept of your libraries.";
const unsent =
  "It also forgets where you stopped in something while your server was away, which the server does not know yet.";
const stays =
  "Files you downloaded, your settings in this browser and everything on your Plex server stay.";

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
        text={[forgotten, ...(Storage.unsentPlaces() === null ? [] : [unsent]), stays].join(" ")}
        action="Sign Out"
        onConfirm={signOut}
        onClose={() => setAsked(false)}
      />
    ) : null,
  };
}
