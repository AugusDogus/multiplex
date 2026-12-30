import { Endpoints, type PlexContext } from "./config";

/**
 * Where a browser signs in at Plex. Nothing but addresses, so that the front door can use them
 * before there is an app.
 */
export const SignInAddresses = {
  /** `POST` here makes a PIN. Strong ones are approved on Plex's own page, without typing them. */
  pin: (endpoints: Endpoints, strong: boolean) => {
    // Plex's sign-in page looks a strong PIN up at clients.plex.tv. plex.tv has no IPv6 address, so
    // a PIN made there can seem to come from another device, and the page then warns of an attack.
    const url = new URL("/api/v2/pins", strong ? Endpoints.clients(endpoints) : endpoints.plexTv);
    url.searchParams.set("strong", strong ? "true" : "false");
    return url;
  },

  /** Plex's page for approving a strong PIN. */
  page: (identity: PlexContext["identity"], code: string, forwardUrl?: string) => {
    const params = new URLSearchParams({
      clientID: identity.clientIdentifier,
      code,
      "context[device][product]": identity.product,
    });
    if (forwardUrl !== undefined) params.set("forwardUrl", forwardUrl);
    return `https://app.plex.tv/auth#?${params.toString()}`;
  },
} as const;
