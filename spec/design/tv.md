# TV design (Apple TV, Android TV, consoles)

One 10-foot design for every client driven by a remote or gamepad. The structure is shared. Focus, motion, menus, text entry and button meaning follow each platform. Sizes come from `primitive.Frame` and `tier` in `spec/tokens/multiplex.tokens.json`; never hardcode them.

## Page frame

Coordinates are the 1920x1080 reference; other tiers scale by logical height and keep their own safe area.

1. **Rail and menu.** A slim rail of icons sits left of the content (`contentInsetPx`). Moving left past the first item opens it into the full menu (`menuWidthPx`, rows `menuItemHeightPx`) over a dimmed page. Moving right or Back closes it and returns focus to where it was.
2. **Ambient artwork.** The focused item's backdrop fills the top right behind everything and fades into the canvas on the left and below. The artwork's own color tints the canvas (`ambientTint`). The tint is weighted by how colorful each part is, since a plain average turns most artwork grey. Grids get only the tint. It follows focus after a short settle, crossfades, and never moves focus or layout. With no artwork, the plain canvas shows.
3. **Title block.** Top left: title art when the server has it, else the title in the display face; then one facts line (year, runtime or time left, rating); then up to three lines of summary, no wider than `copyMaxWidthPx`. On shelf pages it describes the focused item.
4. **Tabs.** A page with sibling views shows a pill of tabs above the title block, which shrinks its title to make room. Resting on a tab shows it, and focus stays on the tab. When tabs do not fit they scroll by whole tabs, with the selected one and the next in view and an arrow for the rest.
5. **Shelves.** The first shelf header is at `shelfTopPx`. Moving down scrolls the next shelf into the same place, so the focused row never moves on screen. A trailing half card shows there is more. Each shelf remembers its focused item.
6. **Side panel.** Options, player settings, long summaries and pickers slide in from the right (`panelWidthPx`) over the dimmed page. Nested choices replace the panel's content. Back goes up one level, then closes. There are no centered option dialogs.

## Menu

Top to bottom: the profile (switches profile or server), Search, Home, every pinned library by name, Live TV when the server has it, All Libraries, Downloads where the platform can download. Settings and sign out live under the profile.

Libraries are first-class: a library is always one press from the open menu. With nothing pinned, list every library on the current server. With several servers, show the server under the library name.

Not in Multiplex: Discover, On Demand, Plex's own free channels, Trending, Activity, community reviews, ads, upsells.

## Pages

- **Home.** Open Watch Together rooms first (still cards with who is in them), Continue Watching, Watchlist, Live TV on now, then the server's own hubs. Empty shelves are left out.
- **Library.** Tabs: Recommended, Library, Collections, Playlists, Categories (only those that have content). Recommended is shelves. Library is a grid (`gridColumns`, or `gridColumnsSd` on Tier 4) with filter and sort chips, the item count, and a letter strip on the right that jumps through the alphabet when sorted by title. The strip is one control: it starts at the current letter, Up and Down step through it, and a jump loads only what it lands on.
- **Movie and episode.** Title block with ratings and director, then actions: Play or Resume, Watch Together, Mark Watched, Watchlist, More. The focused action shows its label; the rest are icons (`actionButtonPx`). Picture, audio and subtitle facts sit at the right of that row. Then cast (`avatarPx` circles) and related titles.
- **Show.** The same page with a Seasons shelf. **Season:** season tabs on top, one row of episode stills, and the actions for the focused episode directly below. The title block follows the focused episode.
- **Search.** Entry on the left, results on the right, updating as you type, grouped by Movies, Shows, Episodes, Music, People. Results name their server when there is more than one.
  - A drawn keyboard has an alphabet for each script it can show: Latin, Cyrillic (Russian, with the letters of Ukrainian and Belarusian), Greek, Georgian, Armenian and Korean, each with the digits. Korean letters come together into syllables as they are typed, Delete takes them out again one by one, and a search leaves out a letter that is not in a syllable yet. Chinese and Japanese cannot be typed. It starts in the one most titles and libraries are in. One key above the letters, which only Up from the top row reaches, goes on to the next alphabet, or back to Latin from one that has been typed in. The choice stays while the app runs.
  - No keys for accents. What is known of Plex's title index (`fts4_metadata_titles_icu`, quoted in user reports as ICU collation at primary strength) ignores case and accents, so `e` finds `é`, `е` finds `ё` and `σ` finds `ς`, but `и` does not find `й`. **Not confirmed on a live server.** `packages/emulate` differs: it looks for the exact letters anywhere in a title, in either case.
- **Live TV.** Opens on the guide, on what is on now. Moving up or down keeps the time, however long the programs in between are: channels down the side, half-hour columns, a line at the current time, the focused program in the title block. Selecting a program on now tunes it and shows progress on that program, because a tune can take over ten seconds.
- **Music.** An album lists its tracks on the left with the cover on the right. What is playing shows in a small bar that focus can reach.
- **Sign-in.** One card with the code and where to enter it. **Profile:** who is watching, the other profiles, the servers, and signing out.
- **Watch Together.** The lobby is a page: title block, who is here and ready, Start for the host, Invite and Leave. In the player, a chip shows sync state and people.
- **Player.** Hidden controls. Any press shows them: title top left, progress and times along the bottom, subtitles and settings above the right end. Down shows chapters, or the next episodes. Settings use the side panel: Quality, Subtitles, Audio, Speed. Skip Intro and Up Next appear bottom right and take focus only when no control has it.

## Focus

- Exactly one element has focus and it is obvious from across a room: artwork lifts (`focus.scale`) with an outline, and buttons and rows fill with the accent.
- Focus is never lost. Loading, refreshing or removing an item moves it to the nearest neighbor. Going back restores the exact item.
- Menus list only what can be used now, and nothing the page already has as a button. Play Next and Add to Queue show only while music plays: leaving a video closes it on a TV, so there is no video queue to join.
- Loading uses shape-matched skeletons that hold focus, or a spinner on the control that was pressed. Never text with an ellipsis.

## Per platform

|               | Apple TV                                                                 | Android TV                                                          | Consoles                                                                                                                                                 |
| ------------- | ------------------------------------------------------------------------ | ------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Rail and menu | System sidebar (`sidebarAdaptable` tab view), Liquid Glass               | `androidx.tv` navigation drawer, collapsed to icons                 | Drawn rail; also L1 / R1 to change tabs                                                                                                                  |
| Focus         | System lift, parallax and specular; no drawn outline on artwork          | Scale plus border and glow (`androidx.tv` defaults with our tokens) | Outline and scale, stepped on Tier 3 and 4                                                                                                               |
| Item options  | Long press opens the system context menu                                 | Long press or Menu key opens the side panel                         | Menu / Start / Options opens the side panel                                                                                                              |
| Back          | Menu / Back: scroll to top, then sidebar, then the system leaves the app | Back: scroll to top, then the drawer, then exit                     | B / Circle, with the platform's own confirm and cancel buttons                                                                                           |
| Text entry    | System search field and keyboard, dictation, phone entry                 | System keyboard and voice search                                    | Drawn keyboard grid                                                                                                                                      |
| Type          | SF Pro                                                                   | Our text face                                                       | Our baked atlas, and outlines for other scripts                                                                                                          |
| Playback      | Play/Pause and swipe scrubbing, system Now Playing                       | Media keys, media session                                           | Confirm toggles, L1 / R1 skip, triggers scrub. With one pair of shoulders, a press skips and holding it scrubs                                           |
| Hints         | None; tvOS has no button legends                                         | None                                                                | One line of button glyphs at the bottom, in the platform's own symbols, and the next shelf's name at its right end                                       |
| Depth         | Glass on floating chrome only                                            | Tonal surfaces, no blur over video                                  | Tier 2: translucent, but a solid menu and side panel, since without a blur the page's words show through. Tier 3 and 4: opaque surfaces, baked gradients |

Reduce Motion and Reduce Transparency (or the platform's equivalent) turn off crossfades, lift and glass.

Structure and proportions were measured from Plex's TV app. No Plex code, icons, artwork, fonts or colors are used.
