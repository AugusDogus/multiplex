import { Route } from "./src/app/router";

/** Where the picture and the front door are, for the sites that preview a link. */
const site = "https://multiplex.gg";

const picture = {
  path: "/link-preview.jpg",
  width: "1200",
  height: "630",
  alt: "A better app for Plex. A library of films in Multiplex, under an evening sky",
} as const;

const tagline =
  "A third-party Plex client for watching TV shows and movies with your friends, without the ads.";

/**
 * What a link to this site looks like where it is shared. A title or room is not named: only its
 * Plex server knows the name, and this site does not ask.
 */
const previews = {
  front: { title: "Multiplex", description: tagline },
  title: {
    title: "Something to watch on Multiplex",
    description:
      "Somebody shared a title on a Plex server. Sign in with Plex to open it. It opens if your account can use that server.",
  },
  room: {
    title: "Come and watch together",
    description: "Somebody shared a Watch Together room. Sign in with Plex to join it.",
  },
  other: { title: "Multiplex", description: tagline },
} as const;
export type LinkPreview = keyof typeof previews;

const escaped = (text: string) =>
  text.replaceAll("&", "&amp;").replaceAll('"', "&quot;").replaceAll("<", "&lt;");

/** Stands in `index.html` where the tags go. */
const mark = "<!-- link preview -->";

export const LinkPreview = {
  all: ["front", "title", "room", "other"] satisfies readonly LinkPreview[],

  of: (href: string): LinkPreview => {
    if (URL.canParse(href) && new URL(href).pathname.startsWith("/about")) return "other";
    switch (Route.parse(href)?.kind) {
      case "Home":
        return "front";
      case "Room":
        return "room";
      case "Item":
      case "Watch":
      case "Collection":
        return "title";
      default:
        return "other";
    }
  },

  /**
   * Where the build will be served from. Railway builds a pull request to try it out, and the picture
   * may not be on the real site yet, so there the tags name the address it gave that build.
   */
  site: (env: Readonly<Record<string, string | undefined>>) => {
    const { RAILWAY_ENVIRONMENT_NAME: name = "", RAILWAY_PUBLIC_DOMAIN: domain = "" } = env;
    return name.includes("-pr-") && domain !== "" ? `https://${domain}` : site;
  },

  /** The file of the build that `serve.ts` answers with. */
  file: (preview: LinkPreview) => (preview === "front" ? "index.html" : `page-${preview}.html`),

  /**
   * The page with its tags in it. Only the front door names its own address: for any other page
   * that would send readers of the link somewhere else.
   */
  into: (page: string, preview: LinkPreview, from = site) => {
    const { title, description } = previews[preview];
    const tags = [
      ["property", "og:site_name", "Multiplex"],
      ["property", "og:type", "website"],
      ...(preview === "front" ? [["property", "og:url", `${from}/`]] : []),
      ["property", "og:title", title],
      ["property", "og:description", description],
      ["property", "og:image", `${from}${picture.path}`],
      ["property", "og:image:type", "image/jpeg"],
      ["property", "og:image:width", picture.width],
      ["property", "og:image:height", picture.height],
      ["property", "og:image:alt", picture.alt],
      ["name", "twitter:card", "summary_large_image"],
      ["name", "twitter:image:alt", picture.alt],
    ].map(
      ([kind, name, content = ""]) => `<meta ${kind}="${name}" content="${escaped(content)}" />`,
    );
    if (!page.includes(mark)) throw new Error(`index.html has lost its ${mark} line.`);
    return page.replace(mark, tags.join("\n    "));
  },
} as const;
