import { BadgeCheck, CreditCard, type LucideIcon, Sparkles } from "lucide-react";
import type { Session } from "~/client/auth";
import { Avatar } from "~/client/home";

export type AccountLink = {
  readonly label: string;
  readonly href: string;
  readonly icon: LucideIcon;
};

/** How the signed-in account reads in the sidebar menu and the phone's You drawer. */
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

  /** What the account pays Plex, linking to where that is managed. */
  subscription: ({ subscription, subscriptionDescription }: Session["user"]): AccountLink => {
    if (subscription?.active === true)
      return {
        label: subscriptionDescription || "Plex Pass",
        href: "https://clients.plex.tv/subscription",
        icon: Sparkles,
      };
    // A restored session does not know yet, so it does not offer an upgrade to a subscriber.
    return subscription === undefined
      ? {
          label: "Plex subscription",
          href: "https://clients.plex.tv/subscription",
          icon: Sparkles,
        }
      : { label: "Get Plex Pass", href: "https://www.plex.tv/plans/", icon: Sparkles };
  },

  /** Account pages Plex hosts itself, each opening in a new tab. */
  links: [
    {
      label: "Plex Account",
      href: "https://app.plex.tv/desktop/#!/settings/account",
      icon: BadgeCheck,
    },
    { label: "Plex Billing", href: "https://clients.plex.tv/users/payments", icon: CreditCard },
  ] satisfies readonly AccountLink[],
} as const;
