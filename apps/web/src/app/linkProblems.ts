/** Why a link did not open, in words for the viewer. */
import { HttpStatusError, ItemNotFound } from "../client/errors";
import { type Described, Problem } from "../client/problem";

export const unknownPage = Problem.say(
  "There is no page at that address, so you are on Home instead.",
);

export const onHome = "You are on Home instead.";

/** Why the page of a link on `server` did not open. `now` says what shows instead. */
export function deadLink(failure: Described, server: string, now: string): Problem {
  const gone =
    (failure instanceof HttpStatusError && failure.status === 404) ||
    failure instanceof ItemNotFound;
  return gone
    ? {
        text: `${server} does not have the title of that link. It may have been removed, or be on another server. ${now}`,
        ...(failure.detail === undefined ? {} : { details: failure.detail }),
      }
    : Problem.of(failure, { before: `That link did not open on ${server}.`, after: now });
}

/** Why a room did not open. One that Plex does not know has ended, or never invited this viewer. */
export const closedRoom = (failure: Described): Problem =>
  failure instanceof HttpStatusError && (failure.status === 404 || failure.status === 403)
    ? {
        text: "This Watch Together room has ended, or you are not invited to it. Ask the host for a new link.",
        details: failure.detail,
      }
    : Problem.of(failure, { before: "The Watch Together room did not open." });

export const linkUnreachable = Problem.say(
  "This link leads to something on a Plex server that this browser cannot reach with your account. If the server is a friend's, ask them to share it with you in Plex. If it is yours, check that it is on. Then open the link again.",
);
