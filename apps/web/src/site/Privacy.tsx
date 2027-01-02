import { Facts, sourceUrl, TextLink, TextPage, TextSection } from "./Site";

/** Every sentence here is about something the web app does. Change both together. */
export function Privacy() {
  return (
    <TextPage
      title="Privacy"
      lead="Multiplex has no accounts and no database. There is no tracking, no advertising and no error reporting in the app. What it needs to remember stays in your browser. This page is about the web app on this site."
    >
      <TextSection title="What stays in your browser">
        <Facts
          facts={[
            {
              name: "Your Plex sign-in",
              says: "The access token Plex gives after you sign in. It is stored as plain text, so anyone who can use this browser profile can use it. Signing out deletes it here.",
            },
            {
              name: "A copy of your Home page",
              says: "Your name, your server’s name and address, and the titles last shown, so the page is there at once next time. Signing out deletes it.",
            },
            {
              name: "The files of this site",
              says: "So that the app opens without a connection. Nothing of yours is in them. They stay after you sign out.",
            },
            {
              name: "A random ID",
              says: "Plex uses it to list this browser as one device. It stays after you sign out.",
            },
            {
              name: "Your choices",
              says: "The library you last opened, autoplay, and light, dark or your own themes. They stay after you sign out.",
            },
            {
              name: "Playback",
              says: "Your playback settings, and the last 500 videos whose audio or subtitles you picked in the player. Each video is kept as the server’s identifier and a file number, without its title. They stay after you sign out.",
            },
            {
              name: "One cookie",
              says: "It remembers whether the sidebar is open, and lasts a week. Like every cookie it is also sent to this site.",
            },
            {
              name: "A sign-in in progress",
              says: "If your browser blocks Plex’s sign-in window, the sign-in code is kept in this tab until you come back.",
            },
          ]}
        />
        <p>
          Signing out does not tell Plex. To end the access itself, remove Multiplex from the
          authorized devices in your Plex account. Clearing this site’s data in your browser deletes
          everything in the list.
        </p>
      </TextSection>
      <TextSection title="Who the app talks to">
        <Facts
          facts={[
            {
              name: "Plex",
              says: "plex.tv and its subdomains, for your sign-in, Plex Home profiles, servers, watchlist, friends and pinned libraries. Rooms run on Plex’s servers, at plex.tv or plex.services. The page with the sign-in button asks Plex for a sign-in code as soon as it opens.",
            },
            {
              name: "Your Plex server",
              says: "Directly, or through Plex’s relay when it cannot be reached otherwise. It hears what you play, how far you got and which audio and subtitles you pick, as with any Plex app.",
            },
            {
              name: "Hosts of pictures",
              says: "Watchlist posters and profile pictures load from the address Plex gives for them, which can belong to another company.",
            },
            {
              name: "open-vsx.org",
              says: "Only if you search for a color theme there in the settings.",
            },
            {
              name: "This site",
              says: "It sends the files of the app. It sees the address you open, which for a shared link says which title, server or room it leads to. Our program writes no log of visits. The company that hosts it handles the connection, and so sees your IP address.",
            },
          ]}
        />
        <p>
          Each of them sees your IP address, as any site you visit does. What Plex does with what it
          receives is in{" "}
          <TextLink href="https://www.plex.tv/about/privacy-legal/">Plex’s Privacy Policy</TextLink>
          .
        </p>
      </TextSection>
      <TextSection title="Check it yourself">
        <p>
          The app is open source. Most of what it stores is in{" "}
          <TextLink href={`${sourceUrl}/blob/main/apps/web/src/app/storage.ts`}>
            storage.ts
          </TextLink>
          , the Plex addresses it uses are in{" "}
          <TextLink href={`${sourceUrl}/blob/main/apps/web/src/client/config.ts`}>
            config.ts
          </TextLink>
          , and the program behind this site is{" "}
          <TextLink href={`${sourceUrl}/blob/main/apps/web/serve.ts`}>serve.ts</TextLink>.
        </p>
      </TextSection>
    </TextPage>
  );
}
