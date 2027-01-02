import type { Session } from "~/client/auth";
import type { VerifiedServer } from "~/client/discovery";
import { Avatar } from "~/client/home";

export type AccountLink = {
  readonly label: string;
  readonly href: string;
};

/** How the signed-in account reads in the sidebar menu, the phone's You drawer and Settings. */
export const Account = {
  avatar: (user: Session["user"]) => Avatar.httpsOnly(user.thumb),

  initials: (name: string) =>
    name
      .split(/\s+/)
      .slice(0, 2)
      .map((part) => part.slice(0, 1).toUpperCase())
      .join("") || "U",

  /** The email, or the username for managed profiles, which have none. */
  detail: (user: Session["user"]) => user.email || user.username,

  /** The plan by name, once that is known and there is one. */
  plan: ({ subscription, subscriptionDescription }: Session["user"]) =>
    subscription?.active === true ? subscriptionDescription || "Plex Pass" : undefined,

  /** Whose a server is and how it is reached, as far as is known: `Owned · Local`. */
  serverDetail: ({ owned, local, relay }: VerifiedServer) =>
    [
      owned === undefined ? undefined : owned ? "Owned" : "Shared",
      local ? "Local" : relay ? "Relay" : "Remote",
    ]
      .filter((part) => part !== undefined)
      .join(" · "),

  /** Whether the server is theirs to look after, and not only shared with them or their Home. */
  owns: (user: Session["user"] | undefined, server: VerifiedServer) =>
    user !== undefined && user.restricted !== true && server.owned === true,

  /** Pages Plex hosts itself, each opening in a new tab. */
  links: (user: Session["user"] | undefined): readonly AccountLink[] => [
    // While nobody knows, a subscriber is not offered an upgrade.
    user?.subscription !== undefined && user.subscription?.active !== true
      ? { label: "Get Plex Pass", href: "https://www.plex.tv/plans/" }
      : { label: "Plex Pass", href: "https://clients.plex.tv/subscription" },
    { label: "Plex Account", href: "https://app.plex.tv/desktop/#!/settings/account" },
    { label: "Plex Billing", href: "https://clients.plex.tv/users/payments" },
  ],
} as const;
