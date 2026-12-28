import { Result } from "effect";
import { useEffect, useState } from "react";
import type { Session } from "../client/auth";
import type { HomeUser } from "../client/home";
import type { WebClient } from "../client/index";
import { runResult } from "./run";

/** The Plex Home's profiles, or none outside a Home. */
export function useHomeUsers(client: WebClient | undefined, session: Session | undefined) {
  const [users, setUsers] = useState<readonly HomeUser[]>([]);
  const token = session?.token;
  useEffect(() => {
    setUsers([]);
    if (client === undefined || session === undefined) return;
    let cancelled = false;
    void runResult(client.home.users(session)).then((result) => {
      if (!cancelled && Result.isSuccess(result) && result.success.kind === "Home")
        setUsers(result.success.users);
    });
    return () => {
      cancelled = true;
    };
    // The live session replaces the restored one with the same token.
  }, [client, token]);
  return users;
}
