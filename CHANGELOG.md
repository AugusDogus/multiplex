# Changelog

What changed for the people who use Multiplex. Changes that only concern the code are in the commit history.

## Unreleased

Nothing has been released yet. This is Multiplex 2, written new after version 1, whose code is still in the history, at commit [`bc1438dd`](https://github.com/AugusDogus/multiplex/tree/bc1438dd38692d0d3501a6e2818e70d3743aea4c). [Status](docs/status.md#apps) says how far each app is.

### New

- **Apps of their own** for the desktop, Android, Android TV, iPhone, iPad and Apple TV, next to the web app, and for consoles: Dreamcast, GameCube, Wii, PlayStation 2, 3 and 4, the first Xbox, Xbox One and Nintendo Switch. Version 1 ran on a real GameCube; these new apps have only run in emulators so far. The apps for PlayStation 5 and Xbox 360 are experiments that cannot be used. They all talk to Plex directly, with no Multiplex server between.
- **Watch Together in every app that can be used**: pick a title, invite friends, and start once everybody is ready.
- **Live TV**: a guide by time, what is on now and how long it still runs. You can go back on a channel and return to live.
- **Music and photos** next to films and shows. Long tracks keep their place, and show their chapters on consoles.
- **Music in the web app** plays on while you browse, with a player at the bottom of the page. An album or a playlist plays from start to end, songs are a list with their lengths, and Play Next and Add to Queue change what follows.
- **A full music player on phones, iPad and Apple TV**: open the bar at the bottom for the cover, a position you can move, Previous, Play, Next and what follows. On Android TV the bar in the music player can be moved too. An artist now plays from start to end, and artists, albums and playlists can be shuffled.
- **Photos in the web app** fill the window, and turn with the arrow keys, a swipe or the buttons at the sides.
- **Albums, artists and photos in the desktop app**: an album or an artist plays from start to end with its cover, a way back to the last song and a list of what follows. A photo opens in a viewer, where the arrow keys turn to the next.
- **The people in a film**: in the web, desktop, phone and TV apps, press a member of the cast to see everything they are in on your server.
- **Watch Together from a show or a season** in the web and desktop apps starts with the episode you are at. Rooms show the poster, names and pictures of who is in them, and the web app can join with a link too.
- **Sign in on Plex's own page** in the web, desktop, Android phone, iPhone and iPad apps. Televisions and consoles show a code.
- **Offline**: the desktop, Android and Apple apps can download a title and catch up on progress later.
- **Downloads on iPhone and iPad** go on while you use other apps, with the screen off, and after a restart. They run one after the other, wait for the network or your server, and go on where they were. A notification says what is still on its way, with Cancel, and when a download is done. A file that your server has to convert first is fetched when you open the app again. On Apple TV, a download that breaks off goes on where it was too.
- **Collections, playlists, albums and artists on iPhone, iPad and Apple TV** have a page with their cover and Play. Songs can be shuffled, and show how long they are.
- **Consoles**: pages in Chinese, Japanese, Korean, Cyrillic, Greek, Georgian, Armenian and Vietnamese, music that plays on while you browse, and films at 0.5 to 2 times the speed.
- **Collections and playlists on consoles** open with their name, how many titles they hold, how long those take, and Play. Their options and the Play button on their tile start them too.

### Better

- Web: the player has Watch Together. Invite friends while a film or an episode plays, and it goes on in the room from where it is.
- Web: the player's settings say when a subtitle costs you HDR or surround sound, because the server has to draw it into the picture.
- Android phones and TV, iPhone, iPad and Apple TV: the player's settings say so too, and name only what is lost on that device.
- Desktop: the player's settings say when a subtitle costs you surround sound, because the server has to draw it into the picture.
- **The web app plays shows and seasons from their poster**, from the episode you are at. The rows of a library's Recommended tab open in full from their title, and if the app ever crashes, a page says so and offers Try Again.
- **Subtitles in the web player** move up while the controls show, so pausing to read a line no longer covers it. They come in four sizes, and the player remembers which you like.
- **Watch Together** is a button beside Play on the page of a movie, show or episode, instead of an entry in the menu, in the web, desktop, Android, iPhone and iPad apps.
- **A server that does not answer** no longer costs you your sign-in. The app says what is wrong, keeps trying, and offers another server.
- **A playlist in the web app** has an address of its own, so Back returns to it, and a reload or a bookmark opens it. Edit on its page renames it and moves its titles up and down.
- **Play answers at once in the web app**: the player opens the moment you press Play, tune a channel or go on to the next episode, instead of after the server has made the stream. If the server cannot, the player says why and offers to try again.
- **Up Next on Android phones** is a card that says when the next episode starts, with Play Now and Dismiss, as in the web, iPhone and iPad apps.
- **Up Next in the web app** no longer cuts off the credits. It offers the next episode when they begin, counts down only in the last five seconds, and goes on the moment the episode ends.
- **A room in the web app says who did what**: "Anna paused", "Anna jumped to 12:30", "Anna joined" or "Anna left" shows over the picture for a moment.
- **Watch Together rooms in the web app** show the poster of what they play and the name of an episode's show, on Home and on the Rooms page. A menu on each has Join and Remove, which takes you out of the room and leaves it to the others. Leaving a room somebody else made now takes it off your list too.
- **Closing the player in a room**, in the web app, goes back to the room's lobby. You keep your seat while the others watch on, and Join takes you to where they are. Back, Escape and a swipe do the same as Close.
- **A Watch Together room goes on to the next episode** in the web app. Up Next counts down as when you watch alone, and everybody in the web app starts the next episode together, without a new invitation. Friends in Plex's own apps are invited to it as to any room. Whoever dismisses the card, has Auto Play off or closed the player stays, and the room's lobby says when the others have gone on, with Follow to go after them.
- **The desktop app goes on with the room** to the next episode too, together with everybody in the web app. Cancel, or closing the player, stays behind, and Follow goes after the others later. A room in the list can be left from there.
- **Consoles go on with the room** to the next episode as well. Whoever closed the player can follow from the lobby, and the options of a room in the list have Leave Room.
- **Android phones and TV go on with the room** to the next episode too, together with everybody in the other apps that do. Dismiss, Auto Play off, or closing the player stays behind, and Follow in the lobby goes after the others later.
- **iPhone, iPad and Apple TV go on with the room** to the next episode too, together with everybody in the other apps that do. Dismiss, Auto Play off, or closing the player stays behind, and Follow in the lobby goes after the others later.
- **The room, from the player**: the Android phone and TV players have a Room button now, as the other apps do. It shows who is watching along and who is still buffering, with Invite Friends and Leave Room.
- **The web player remembers** how loud it was and how fast it played, and stays in full screen from one episode to the next. A click beside an open menu only closes it, the mouse pointer hides with the controls, and more keys work: the arrows up and down for volume, Shift with an arrow for 30 seconds, and 0 to 9 for a place in the film.
- **Jumping in a film or an episode** in the web app takes under a second when the server converts it, instead of three to six. Going back to where you were after a long jump no longer leaves the picture standing still.
- **Going on with a film or an episode** in the web app starts about two seconds sooner, and so does changing its quality, audio or subtitles, or joining a room that is already playing.
- **The web app says what it did** at the bottom of the window: marked as watched, added to your watchlist or a playlist, removed from Continue Watching. What went wrong stands there too, however far down the page you are.
- **On iPhone, iPad and Apple TV** a converted film, episode or song also goes on about two seconds sooner, and so do a change of its quality, audio or subtitles, and joining a room that is already playing.
- **After a long pause** a video goes on where it was, even if the server has dropped the stream.
- **The web player answers at once**: the picture follows the seek bar while you drag it, a tap on a phone brings the controls without a delay, a skip shows how far it went, and the settings show that a new audio track, subtitle or quality is on its way. Quality says what the file is, and recorded TV has Skip Commercial.
- **Continue Watching in the web app** has what you began on all your servers, the latest first, as version 1 had: every server with a pinned library joins. Playing, marking and removing a card works on the server it is from.
- **Pinned libraries with the same name** on two servers say in the web app which server each is on.
- **Home in the web app stays on its server** when you open a library, a search result or a link on another one, and is there as you left it when you go back. Which server Home shows is chosen in Settings, or under You on a phone.
- **Libraries on your other servers** open at once in the web app, and are there again when you go back to them. Before, the app first read everything that server has.
- **Libraries in the web app**: Back undoes a filter or a sort, the Library button on a phone returns to the tab and filters you left, a library shows only the tabs that your server offers for it, and tabs and collections are links that open in a new tab.
- **The desktop app** opens sooner, because it no longer loads every title first.
- **The desktop app on Linux** goes on with a converted film or episode about two seconds sooner, and so do a change of its quality, audio or subtitles, and joining a room that is already playing.
- **Downloads on Android** go on while you use other apps, with the screen off, and after a restart of the phone. They wait for the network or your server and go on where they were. A notification shows how far they are, with Cancel, and the Downloads page lists what is still on its way.
- **The Android app** is much smaller: 3.7 MB instead of 19 MB.
- **The TV guide in the web app** offers to have your server fetch the guide again when it is empty. Pointing at a channel shows its full name, and the description of a long program follows the pointer.
- **Consoles**: Sign Out asks once more before it signs you out. A filtered library says what it is filtered by. A wrong PIN is told right above the digits, and the audio track of a title stands beside its buttons.
- **Continue Watching on a phone** has Restart in the web app's sheet again, and says when you last watched, the age rating, the library and the server.
- **Search in the web app** says in the middle that it is searching, or that there is nothing, and Reset saved themes asks before it does.
- **The desktop app** fills the width of its window with posters and always shows the name of the page you are on. Its menus have pictures beside their entries, and the player's menus open above the seek bar.
- **Collections and playlists in the desktop app** have a page like a film's: the cover, how much is in it and how long that takes, Play, and Shuffle for songs.
- **The lobby** of a Watch Together room says who has not joined yet, and when everybody you invited is ready, in the web, desktop, phone and TV apps.
- **The TV guide** on Android phones: names of channels and programs are no longer broken in the middle of a word or cut after a few letters, and the line for now stays clear of the titles.
- **Collections and playlists** in the web app have a page like a film's: the cover, how much is in it and how long that takes, Play, Shuffle for songs, and Share for a collection.
- **Search in the web app** finds people too, each of them once, with the libraries they are in.
- **iPhone, iPad and Apple TV**: buttons no longer cut their own word short, posters on iPad start where the page does, and in the TV guide no line runs through the titles and channels go by their name. On Apple TV a list opens on the entry that is chosen.
- **A film's page in the web app** shows its art as wide as the page, up to the top, instead of in a box.
- **Libraries in the web app** take their light from the posters: the page glows in the colors of the one you point at.
- **Browsing the web app** answers at once: a library, a tab, a film or a show you go back to is there as you left it, with its place and all it had loaded, and is brought up to date behind that. Home notices by itself what you watch on another device. Resting the pointer on a poster or a library in the sidebar gets its page ready.
- **Very large libraries in the web app**: the scrollbar covers the whole library from the start, so you can drag it to the middle or to the end and the titles there show up. The app stays quick and light however far you scroll, arrow keys move from poster to poster, and Back finds the film you opened even if the window has another width by then.
- **One odd title no longer hides the rest in the web app**: when a server sends something about a title that makes no sense, only that detail is missing. Before, it could keep a list, a page or the whole app from opening.
- **The TV guide** in the web app names its channels on a phone, and its hours scroll sideways, so program titles can be read.
- **One odd title no longer hides the rest in the desktop app**: when a server sends something about a title, a library or a person that makes no sense, only that detail is missing. Before, it could keep a list, a page or the whole app from opening. Home now says so when its rows cannot be read.
- **One odd entry no longer hides the rest on consoles**: when a server, a room or a group of search results says something that makes no sense, only that is missing. Before, it could keep the search or the whole app from opening.

### Fixed

- Android, iPhone, iPad and Apple TV: the dashboard of your Plex server shows what a device really gets, such as converted sound, and not only what is in the file.
- Android phones and TV: 4K and HEVC films that need only their sound converted no longer turn plain green in places.
- Web on iPhone: after going on in the middle of a film, captions, "Skip intro" and rooms are no longer some seconds off. Films also start and jump sooner there.
- Android phones and TV: a jump to a place that is not loaded goes on sooner in a video that the server converts. Going forward again to where you were before a jump back no longer leaves the picture standing still.
- Android phones and TV: a film, an episode or a spoken book that the server converts starts sooner when it goes on in the middle. So it does after a change of quality or audio, and when you join a room that is far along.
- Android 17: when a server does not answer and the app may not reach your home network, it says so, and Allow Access lets you change that.
- Android phones and TV: a video this device fails to play goes on by itself, converted by your server, instead of stopping with an error.
- Android phones and TV: Original quality keeps HEVC, 4K and HDR video and surround sound when only the file format or the sound has to be converted.
- Android phones and TV: a film or an episode that goes on in the middle shows its captions, Skip Intro and place at the right time, and stays in step in a room, also when the server sends its video as it is.
- Android 17: the app asks to reach your home network, so servers at home stay reachable.
- Android phones and TV: the screen stays on while a video plays, the notification opens the app, and closing the picture-in-picture window pauses the video instead of leaving its sound on. In a room the others go on, and you catch up when you come back.
- Android TV: Back takes back a jump you have not finished, and holding Fast Forward or Rewind keeps going, as holding Left or Right does.
- iPhone, iPad and Apple TV: Original quality keeps HEVC, 4K and HDR video and surround sound when only the file format or the sound has to be converted.
- iPhone, iPad and Apple TV: a film or an episode that goes on in the middle shows its captions, Skip Intro and place at the right time, and stays in step in a room, also when the server sends its video as it is.
- Web: after going on in the middle of a film, captions, "Skip intro" and rooms are no longer some seconds off. That happened when the server sent the picture as it is, and jumping about in such a film now asks for the right piece at once.
- Web: 4K and HEVC films stay as they are if the browser can show them. "Original" had the server make them anew, with sound in two channels, when only the sound or the kind of file did not fit.
- Desktop: after going on in the middle of a film that the server sends in pieces with the picture as it is, or jumping in it, subtitles, the saved place and rooms are no longer some seconds off.
- Consoles: after going on in the middle of a film, or jumping in it, the saved place, "Skip Intro" and rooms are no longer some seconds off. That happened with films so small that the server sent the picture as it is.
- Android phones and TV: one title, server or library with a detail that makes no sense no longer keeps the app, a page or a list from opening. Only that detail is missing, or that one entry.
- iPhone, iPad and Apple TV: one title, server or library with a detail that makes no sense no longer keeps the app, a page or a list from opening. Only that detail is missing, or that one entry.
- Consoles: a room you leave stays there for the others, also when it was yours, and closing the app keeps your place in it.
- Android phones and TV: leaving a Watch Together room, or removing it from Home, takes you out of it for good, also if somebody else made it. The others keep the room. Closing the app, or opening another room, no longer leaves it for you.
- iPhone, iPad and Apple TV: leaving a Watch Together room takes you out of it for good, also if somebody else made it, and any room on Home can be removed. The others keep the room. Playing something else no longer leaves it for you.
- Desktop: quitting the app or losing the connection keeps your place in a Watch Together room. Only Leave gives it up, and then the others keep the room, also when it was yours.
- Consoles: anyone in a Watch Together room can start it, not only its host, as in Plex's own apps. The lobby says who has not joined yet.
- Web: anyone in a Watch Together room can start it, and it no longer waits until everybody has loaded, as in Plex's own apps. A friend in Plex's app used to block Start, and did not see who had joined from here.
- Android phones and TV: anyone in a Watch Together room can start it, and it no longer waits until everybody has loaded, as in Plex's own apps. A friend in Plex's app used to block Start, and did not see who had joined from here.
- iPhone, iPad and Apple TV: anyone in a Watch Together room can start it, and it no longer waits until everybody has loaded, as in Plex's own apps. A friend in Plex's app used to block Start, and did not see who had joined from here.
- Desktop: anyone in a Watch Together room can start it, and it no longer waits until everybody has loaded, as in Plex's own apps. A friend in Plex's app used to block Start.
- Web: signing in goes to Plex and back in the same page, instead of a pop-up window. While your server answers, the page shows as a skeleton, without a card over it.
- Web: posters no longer flash an icon before their picture, more of them fit in a library, and the links to the show and the season on an episode's page no longer restart the app and stop the music.
- Web: what shows while a page loads has the shape of that page: rows for Recommended, posters for seasons, stills for episodes. Reloading a film, or opening a link to one, no longer shows Home first.
- Web: the app brings its own font, Inter, instead of showing whichever one your device has. Grey text is easier to read in light mode.
- A finished title counts as watched once, not twice.
- **Music that a device cannot play itself** plays again: the web, Android, iPhone, iPad and Apple TV apps now tell the server what to convert it to. In the web app, audiobooks and songs in MP4 files play as they are.
- Web: a song that was stopped halfway no longer counts as begun, since it always starts over. Spoken books still go on where they were.
- Web: an album or a playlist of spoken chapters gives its length, and no longer calls the chapters songs.
- Web: the next song or episode no longer fails to start now and then right after the one before it.
- Search finds collections.
- Consoles: search lists each person once, with the libraries they are in, and their page has a shelf for each of those. Before, somebody in both films and shows was listed twice. A member of the cast, opened from a title, leads to everything they are in as well, and not only to what is in the library of that title.
- Phones and TVs: a song you left in the middle starts from the beginning again, and Continue Watching plays it without asking first. A spoken book goes on where it was, also from its album and when the next chapter follows.
- Phones, iPad and Apple TV: search finds people too, and opens the page with everything they are in. Somebody who is in several libraries is listed once.
- Android TV: Downloads lists what is still on its way, with how far it is, Cancel and Try Again. Before, it said that nothing was downloaded while a download was running.
- iPhone, iPad and Apple TV: a video that stops because the server is gone says so, instead of blaming the device. If the server only stays silent, the app says that too, after half a minute. In a Watch Together room, Retry goes on from where the room is.
- Watch Together: two seeks in quick succession end at the second one. The first no longer comes back and undoes it.
- Android: a video that stopped in a Watch Together room no longer says that it is syncing and that your place is kept. Retry goes on from where the room is.
- Desktop: search finds up to twenty of each kind on a server, instead of three. It lists each person once, with the libraries they are in, keeps two people of one name apart, and opens their page on whichever server knows them.
- Desktop: 10-bit films show a picture on Linux. Holding an arrow key no longer freezes a film. Subtitles come on time and in the chosen language.
- Web: when the server goes away during a film, the player says so within ten seconds instead of showing a spinner for forty, and **Try Again** goes on from the same place. In a room it goes on where the room is. "Playback continues" no longer stands beside a picture that has stopped.
- Desktop: when the server goes away during a film, the player stays open and says so within ten seconds. **Try Again**, or Play, goes on from the same place, and in a room from where the room is. Before, the player closed, or stood still with a message about a failed request.
- Android phone and iPhone: with very large text, the mini player, the library's tabs and the player's title are no longer cut off or covered. On Android the names in the tab bar no longer run into each other, and holding one shows it large. On a small Android phone held sideways, You is back in the bar.
- Desktop: a download goes on where it was when its connection breaks. A Plex server cuts it off whenever something you played stops, and that used to end it. If the file was replaced on the server meanwhile, the download stops and never mixes the two. A server that takes long to answer no longer leaves up to ten seconds of silence before the next song or episode.
- Desktop: a spoken book goes on where it was left. A song under 20 minutes always starts over and no longer shows how much is left, and Play on an album starts at its first song.
- Desktop: an album or a playlist of spoken chapters gives its length, and no longer calls the chapters songs.
- iPhone, iPad and Apple TV: search lists up to ten of each kind. Before, it stopped at three.
- iPad: Search opens with its field ready to type in. Before, a second magnifying glass had to be pressed first.
- iPhone, iPad and Apple TV: Play on an album, an artist or a playlist says Resume when it goes on in the middle of a spoken book.
- Phones and TVs: an album of spoken chapters gives its length, and no longer calls the chapters songs.
- iPhones with a Home button: after a video, or after the phone was held sideways, the top of a page no longer sits under the clock.
- Phones and TVs: when plex.tv is what does not answer, the page says so in its heading too, instead of naming your server.
- iPhone, iPad and Apple TV: **Leave Room** in the player stops the video and goes back to the page the room was opened from, as in every other app. Before, it played on for you alone. The button is no longer cut on iPad.
- Android 12 and older: the app no longer closes itself as Home opens when the server has Live TV, nor in Watch Together, when switching profiles or on the watchlist.
- iPhone, iPad and Apple TV: the next song or episode no longer stays silent for half a minute now and then, and a song or film that the server cuts off in the middle goes on after a few seconds. When the server is gone, Retry goes on from the same place instead of the beginning.
- Consoles: in the TV guide, a step past a channel's last program no longer lands on nothing, and the line for the current time no longer touches the names. Button hints can be read over a bright picture after playback has stopped. The menu marks All Libraries, not Home, while you are in a library that is not pinned. A title's page no longer opens with the picture of the page before it. When a video stops, the card says why in the same words as the other apps, with **Try Again**.
- Web and desktop: a season names its show and leads to it, and a title offers to mark it as watched or as unwatched, not both.
- Android: a menu offers one mark too, and a title you have only begun is still to be watched. Rooms on Home show the pictures of the people in them. An album says who it is by. In the player, the title and the bar keep the same distance from the edges, on phones and on TV.
- iPhone, iPad and Apple TV: a menu offers one mark, and a title you have only begun is still to be watched. In a room that is playing, nothing offers Start any more, and the lobby says who is watching.
- Web: error pages look alike and say what to do. A collection stays in its library, and Play on an artist plays everything by them.
- Web: a page opens at its top, and Back returns to where you were on the page before.
- Desktop: a photo opens. Before, it was handed to the video player, which closed again without a word. Play shows on the posters of Continue Watching.
- Desktop: messages about something that failed say so in plain words, without codes.
- Consoles: Play on a spoken book, or on whoever reads it, goes on with the chapter the book is at, however far in that is, instead of starting with the first one. A book's page says how long it is, not how many songs it has.
