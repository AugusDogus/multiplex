import { notPlex } from "~/components/v1/SignIn";
import { sourceUrl, statusUrl, TextLink, TextPage, TextSection } from "./Site";

export function About() {
  return (
    <TextPage
      title="About Multiplex"
      lead="Multiplex is an app for people who have a Plex server, or a friend with one. It plays films, shows, music, photos and live TV from that server, and keeps everyone in a room on the same second."
    >
      <TextSection title="How rooms work">
        <p>
          Rooms use Plex’s own Watch Together service, so everyone needs a Plex account and access
          to the server the film is on. When one person pauses or skips, it happens for all. An app
          that drifts a little plays slightly faster or slower until it fits again, and one that is
          far off jumps.
        </p>
      </TextSection>
      <TextSection title="Where it runs">
        <p>
          The web app is ready to use. There are also apps for Linux, Android, Android TV, iPhone,
          iPad, Apple TV and game consoles from the Dreamcast to the PS4, which you build yourself
          for now. The first version of Multiplex played on a real GameCube.{" "}
          <TextLink href={statusUrl}>How far each app is</TextLink> has the details, and what is
          still missing.
        </p>
      </TextSection>
      <TextSection title="Who makes it">
        <p>
          Multiplex is made by <TextLink href="https://github.com/AugusDogus">AugusDogus</TextLink>.
          It is open source under the MIT license. The code is on{" "}
          <TextLink href={sourceUrl}>GitHub</TextLink>, and so is the place to report a problem.
        </p>
        <p>{notPlex} Plex is a trademark of its owner.</p>
      </TextSection>
    </TextPage>
  );
}
