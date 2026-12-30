import { Route } from "../app/router";

/**
 * What an address opens. The app answers every {@link Route}; `/about` and `/privacy` are pages
 * about Multiplex itself, which open without the app and so without talking to Plex. Anything else
 * does not exist: `serve.ts` answers it with 404, and the page says so.
 */
export type SitePage = "App" | "About" | "Privacy" | "NotFound";

export const SitePage = {
  of: (href: string): SitePage => {
    if (!URL.canParse(href)) return "NotFound";
    const { pathname } = new URL(href);
    if (/^\/about\/?$/.test(pathname)) return "About";
    if (/^\/privacy\/?$/.test(pathname)) return "Privacy";
    return Route.parse(href) === undefined ? "NotFound" : "App";
  },
} as const;
