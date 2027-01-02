import {
  ArrowLeft,
  ArrowLeftRight,
  Check,
  ChevronRight,
  LogOut,
  type LucideIcon,
  Server,
  Settings,
  Users,
} from "lucide-react";
import { type ReactNode, useRef, useState } from "react";
import { ProfileRows, type SwitchProfile } from "~/app/Profiles";
import { useBackStep } from "~/app/useBackStep";
import type { Session } from "~/client/auth";
import type { VerifiedServer } from "~/client/discovery";
import type { HomeUser } from "~/client/home";
import { Button } from "~/components/ui/button";
import { Drawer, DrawerPopup, DrawerTitle } from "~/components/ui/drawer";
import { Account } from "./account";
import { AccountFace } from "./AccountFace";
import { useSteady } from "./useSteady";

export interface AccountActions {
  /** Unknown until the account has answered. */
  readonly session: Session | undefined;
  /** What this browser calls the account until then. */
  readonly userName?: string | undefined;
  /** Home's. */
  readonly server: VerifiedServer | undefined;
  readonly servers: readonly VerifiedServer[];
  /** The Plex Home's profiles; empty outside a Home. */
  readonly homeUsers: readonly HomeUser[];
  readonly onSwitchProfile: SwitchProfile;
  readonly onSwitchServer: (machineIdentifier: string) => void;
  /** Shows what goes on on the account's own server; absent for whoever has none. */
  readonly onOpenServer?: (() => void) | undefined;
  readonly onSignOut: () => void;
}

type View = "Account" | "Profiles" | "Servers";

const rowClass =
  "active:bg-accent/60 focus-visible:ring-ring flex min-h-13 w-full items-center gap-3 px-4 py-2 text-left text-base outline-none focus-visible:ring-2 focus-visible:ring-inset";
const groupClass = "bg-muted/60 divide-border/60 shrink-0 divide-y overflow-hidden rounded-xl";

/** Who is signed in, and what they can change, on a phone. The lists open in the same drawer. */
export function AccountDrawer(
  props: AccountActions & {
    readonly open: boolean;
    readonly onOpenChange: (open: boolean) => void;
    readonly onSettings: () => void;
  },
) {
  const { session, server, onOpenServer } = props;
  const servers = useSteady(props.servers, props.open);
  const homeUsers = useSteady(props.homeUsers, props.open);
  const popup = useRef<HTMLDivElement>(null);
  /** As tall as the account itself, whatever list is in it. */
  const [height, setHeight] = useState<number>();
  const [view, setView] = useState<View>("Account");
  /** The list that was open last, whose row gets the focus back. */
  const [last, setLast] = useState<View>("Account");
  const step = useBackStep(props.open && view !== "Account", () => setView("Account"));
  const plan = session && Account.plan(session.user);

  function show(next: View) {
    if (view === "Account") setHeight(popup.current?.offsetHeight);
    setView(next);
    setLast(next);
  }
  function close() {
    props.onOpenChange(false);
    show("Account");
  }

  return (
    <Drawer open={props.open} onOpenChange={(open) => (open ? props.onOpenChange(true) : close())}>
      <DrawerPopup
        ref={popup}
        className="max-h-[85vh]"
        showBar
        style={view === "Account" ? undefined : { height }}
      >
        {view === "Account" ? (
          <div className="flex min-h-0 flex-col gap-3 overflow-y-auto px-4 pt-5 pb-[calc(env(safe-area-inset-bottom)+--spacing(4))]">
            <div className="flex shrink-0 items-center gap-3.5 pb-1">
              <AccountFace session={session} name={props.userName} className="size-12" />
              <div className="min-w-0 flex-1">
                <DrawerTitle className="truncate leading-tight">
                  {session?.user.title ?? props.userName ?? "Your account"}
                </DrawerTitle>
                {plan === undefined ? null : (
                  <p className="text-muted-foreground truncate text-sm">{plan}</p>
                )}
              </div>
            </div>
            <div className={groupClass}>
              {homeUsers.length > 1 ? (
                <Row
                  icon={Users}
                  label="Switch Profile"
                  value={`${homeUsers.length} profiles`}
                  autoFocus={last === "Profiles"}
                  onClick={() => show("Profiles")}
                />
              ) : null}
              {servers.length > 1 ? (
                <Row
                  icon={ArrowLeftRight}
                  label="Switch Server"
                  value={server?.name}
                  autoFocus={last === "Servers"}
                  onClick={() => show("Servers")}
                />
              ) : null}
              {onOpenServer === undefined ? null : (
                <Row
                  icon={Server}
                  label="Server"
                  onClick={() => {
                    close();
                    onOpenServer();
                  }}
                />
              )}
              <Row
                icon={Settings}
                label="Settings"
                onClick={() => {
                  close();
                  props.onSettings();
                }}
              />
            </div>
            <div className={groupClass}>
              <button
                type="button"
                className={rowClass}
                onClick={() => {
                  close();
                  props.onSignOut();
                }}
              >
                <LogOut aria-hidden="true" className="size-5 shrink-0" />
                Sign Out
              </button>
            </div>
          </div>
        ) : view === "Profiles" ? (
          <List title="Switch Profile" onBack={step.back}>
            <ProfileRows
              users={homeUsers}
              currentId={session?.user.id}
              className={rowClass}
              onSwitch={props.onSwitchProfile}
            />
          </List>
        ) : (
          <List title="Switch Server" onBack={step.back}>
            {servers.map((entry) => {
              const isCurrent = entry.machineIdentifier === server?.machineIdentifier;
              return (
                <li key={entry.machineIdentifier}>
                  <button
                    type="button"
                    aria-current={isCurrent ? "true" : undefined}
                    className={rowClass}
                    onClick={async () => {
                      await step.leave();
                      close();
                      props.onSwitchServer(entry.machineIdentifier);
                    }}
                  >
                    <span className="grid min-w-0 flex-1 leading-tight">
                      <span className="truncate">{entry.name}</span>
                      <span className="text-muted-foreground text-sm">
                        {Account.serverDetail(entry)}
                      </span>
                    </span>
                    {isCurrent ? <Check aria-hidden="true" className="size-4 shrink-0" /> : null}
                  </button>
                </li>
              );
            })}
          </List>
        )}
      </DrawerPopup>
    </Drawer>
  );
}

function Row(props: {
  readonly icon: LucideIcon;
  readonly label: string;
  readonly value?: string | undefined;
  readonly autoFocus?: boolean;
  readonly onClick: () => void;
}) {
  const { icon: Icon } = props;
  return (
    <button
      type="button"
      autoFocus={props.autoFocus === true}
      onClick={props.onClick}
      className={rowClass}
    >
      <Icon aria-hidden="true" className="size-5 shrink-0" />
      <span className="shrink-0">{props.label}</span>
      <span className="text-muted-foreground min-w-0 flex-1 truncate text-right text-sm">
        {props.value}
      </span>
      <ChevronRight aria-hidden="true" className="text-muted-foreground size-4 shrink-0" />
    </button>
  );
}

function List(props: {
  readonly title: string;
  readonly onBack: () => void;
  readonly children: ReactNode;
}) {
  return (
    <>
      <div className="flex shrink-0 items-center gap-2 px-2 pt-4 pb-2">
        <Button
          type="button"
          variant="ghost"
          size="icon"
          className="size-11"
          aria-label="Back"
          autoFocus
          onClick={props.onBack}
        >
          <ArrowLeft className="size-5" />
        </Button>
        <DrawerTitle>{props.title}</DrawerTitle>
      </div>
      <div className="min-h-0 overflow-y-auto px-4 pb-[calc(env(safe-area-inset-bottom)+--spacing(4))]">
        <ul className={groupClass}>{props.children}</ul>
      </div>
    </>
  );
}
