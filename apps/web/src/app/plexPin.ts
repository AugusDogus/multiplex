/**
 * Signing in on Plex's own page, in this window. Without Effect or the app's client: the front door
 * has this before there is an app.
 */
import { ClientIdentity, Endpoints } from "../client/config";
import { Problem } from "../client/problem";
import { SignInAddresses } from "../client/signInAddresses";
import { clientIdentifier } from "./clientId";
import { PendingAuth } from "./pendingAuth";

const minute = 60_000;

type Answer =
  | { readonly kind: "Pin"; readonly pin: PendingAuth; readonly expiresAtMs: number }
  | { readonly kind: "Failed"; readonly problem: Problem };

const failed = (text: string): Answer => ({ kind: "Failed", problem: Problem.say(text) });
const unreachable = failed("Plex did not answer. Check your connection, then try again.");
const busy = failed("Plex is getting too many requests. Wait a minute, then try again.");
const unwell = failed("Plex has a problem right now. Try again in a moment.");
const storageBlocked = Problem.say(
  "This browser does not let Multiplex save anything, and signing in needs that. Allow site data for this page, then try again.",
);

async function request(identity: ClientIdentity): Promise<Answer> {
  try {
    const response = await fetch(SignInAddresses.pin(Endpoints.live(), true), {
      method: "POST",
      headers: { Accept: "application/json", ...ClientIdentity.headers(identity) },
      redirect: "error",
      signal: AbortSignal.timeout(10_000),
    });
    if (response.status === 429) return busy;
    if (!response.ok) return unwell;
    const answer: unknown = await response.json();
    const pin = PendingAuth.parse(answer);
    if (pin === undefined) return unwell;
    const expiresAt =
      typeof answer === "object" && answer !== null && "expiresAt" in answer
        ? Date.parse(String(answer.expiresAt))
        : Number.NaN;
    const soon = Date.now() + 5 * minute;
    return {
      kind: "Pin",
      pin,
      expiresAtMs: Number.isNaN(expiresAt) ? soon : Math.min(expiresAt, soon),
    };
  } catch {
    return unreachable;
  }
}

type Asked = {
  /** Whom Plex makes the PIN for. Its page must be opened as the same browser. */
  readonly identity: ClientIdentity;
  readonly answer: Promise<Answer>;
};
let ahead: Asked | null = null;

function ask(): Asked {
  const identity = ClientIdentity.make(clientIdentifier());
  return { identity, answer: request(identity) };
}

const lasts = (answer: Answer) =>
  answer.kind === "Pin" && answer.expiresAtMs - Date.now() > minute / 2;

export const PlexSignIn = {
  /** Asks for a PIN ahead of time, so that the button goes to Plex at once. */
  prefetch: () => {
    ahead ??= ask();
  },

  /** Signed in: the PIN made ahead is of no use any more. */
  drop: () => {
    ahead = null;
  },

  /**
   * Leaves for Plex's page, which sends the viewer back to this address. Only an answer of what went
   * wrong comes back from here.
   */
  go: async (): Promise<Problem | undefined> => {
    const early = ahead;
    ahead = null;
    let asked = early ?? ask();
    let answer = await asked.answer;
    // It got old, or failed before anybody wanted it.
    if (early !== null && !lasts(answer)) {
      asked = ask();
      answer = await asked.answer;
    }
    if (answer.kind === "Failed") return answer.problem;
    if (!PendingAuth.save(answer.pin)) return storageBlocked;
    const { href } = window.location;
    window.location.assign(SignInAddresses.page(asked.identity, answer.pin.code, href));
    return undefined;
  },

  /** Calls `onBack` when the browser's Back button brings this page back as it was left. */
  watchBack: (onBack: () => void): (() => void) => {
    const shown = (event: PageTransitionEvent) => {
      if (!event.persisted) return;
      PendingAuth.clear();
      onBack();
    };
    window.addEventListener("pageshow", shown);
    return () => window.removeEventListener("pageshow", shown);
  },
} as const;
