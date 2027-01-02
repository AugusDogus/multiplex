import type { Session } from "~/client/auth";
import { Avatar, AvatarFallback, AvatarImage } from "~/components/ui/avatar";
import { Account } from "./account";

/** The picture of the signed-in account, or its initials. */
export function AccountFace(props: {
  readonly session: Session | undefined;
  /** What this browser calls the account until Plex has answered. */
  readonly name?: string | undefined;
  readonly className: string;
  readonly fallbackClassName?: string;
}) {
  const user = props.session?.user;
  const picture = user && Account.avatar(user);
  const name = user?.title ?? props.name;
  return (
    <Avatar className={props.className}>
      {picture === undefined ? null : <AvatarImage src={picture} alt={name ?? ""} />}
      <AvatarFallback className={props.fallbackClassName}>
        {name === undefined ? null : Account.initials(name)}
      </AvatarFallback>
    </Avatar>
  );
}
