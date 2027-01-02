# Server page

What goes on on a server, for the one who owns it: who watches now, what was played, and what was played most. The web app has it (`apps/web/src/app/ServerPage.tsx`, requests in `apps/web/src/client/activity.ts`); Android, Apple, desktop, TV and consoles build from this. It only looks. Nothing on it stops a stream or changes the history.

## Who sees it, and where

- Only an account that owns a server: `owned` in `GET /api/v2/resources`, and not `restricted` in `GET /api/v2/user`, which is a profile that somebody else manages. For everybody else there is no entry at all.
- The way in is in the account menu, as **Server**, just above Settings. Choosing another server stands above it as **Switch Server**, under Switch Profile, with an icon of its own.
- It opens on Home's server if that is the account's own, else on the first one that is.
- Title: the name of the server. Under it three tabs: **Now Playing**, **History**, **Top Played**. On TV and consoles they are the tabs of a library. A remote's Back leaves the page.

## Requests

All go to the server with its own token, and all are `GET`. A server calls its owner `1` and everybody else by their plex.tv number, so the name and the picture of `1` are those of the signed-in account. The pictures of the others come from the friends and the Home.

| For         | Request                                                                                                                      | Who may ask                               |
| ----------- | ---------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------- |
| Now Playing | `/status/sessions`                                                                                                           | The owner; others get 403                 |
| History     | `/status/sessions/history/all?sort=viewedAt:desc` with `X-Plex-Container-Start` and `-Size`, `accountID`, `librarySectionID` | Anyone, but only the owner sees everybody |
| Top Played  | The same with `viewedAt>=<seconds>`, 1000 at a time until `totalSize`                                                        | As above                                  |
| Names       | `/accounts`; leave out the one without a name                                                                                | The owner; others get 403                 |

A title that was deleted since stays in the history without `ratingKey` and pictures. It shows by its name and opens nothing.

## Now Playing

One card each, in the order they began (`sessionKey`), so that nobody changes places: poster, title, episode, face and name, device and app, then `Original` or `Converting video and audio` with the speed (`Session.bandwidth`), then a bar with the time left. Something paused has the pause sign over its poster. `TranscodeSession.videoDecision` and `audioDecision` say what is converted; `copy` is not converting. Live TV has no length and says `Live` instead of the bar.

Ask again 5 seconds after each answer, only while the page is on screen, and at once when it comes back. Cards change in place. This is the one part that is not kept over a restart: of the last time it would be untrue. Nobody there: `Nobody is watching right now.`

## History

Rows, the newest first: poster, title, episode or artist, face, name, and how long ago (`5m ago`, `3h ago`, `2d ago`, after a week the date). 60 at a time, the next before the end is reached. An episode goes by its show and opens itself.

Two filters: the person (`Everyone`) and the library (`All Libraries`). The menu lists the owner and whoever is in the latest plays; everybody else the server knows is folded under `Others`. The old rows stay until the filtered ones are there, with a spinner in the button that was pressed.

Plays that are added while somebody reads push the others down a place. Know rows by `historyKey`, show none twice, and read the first page again when the page opens.

## Top Played

Movies and TV Shows, each a numbered list: poster, title, number of plays, and by whom, the most first (`Augie (12) · Julia (3)`, at most three names and `2 more`). Side by side on a wide window, one under the other on a phone. Ten each, the rest behind `Show 12 More`. Last 7 Days, Last 30 Days (the usual one) or Last Year.

Count it from the history: a film by its own number, an episode for its show. What was only marked as watched is not in the history and does not count. Equal numbers stay in the order of the history, the latest first.

## Everywhere

What was here before is here at once on the second visit, apart from Now Playing, and the fresh answer replaces it in place. Keep it per account and drop it at sign-out. A skeleton in the shape of the rows stands for what never came. What fails says so where the rows would be, with Try Again, and the tabs and filters stay.
