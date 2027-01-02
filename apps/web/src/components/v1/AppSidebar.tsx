import {
  ArrowLeft,
  ArrowLeftRight,
  Bookmark,
  CircleUserRound,
  ChevronsUpDown,
  Command,
  Home,
  LogOut,
  type LucideIcon,
  MonitorPlay,
  MoreHorizontal,
  Palette,
  Server,
  Settings,
  Users,
} from "lucide-react";
import { useState } from "react";
import { InAppLink } from "~/app/inAppLink";
import { type Destination, Route, type SettingsPage, settingsPages } from "~/app/router";
import type { LibraryRow } from "~/app/serverLibraries";
import { PinDialog, ProfileFace, useProfileSwitch } from "~/app/Profiles";
import { Home as HomeProfile } from "~/client/home";
import {
  Menu,
  MenuCheckboxItem,
  MenuGroup,
  MenuGroupLabel,
  MenuItem,
  MenuPopup,
  MenuSeparator,
  MenuSub,
  MenuSubPopup,
  MenuSubTrigger,
  MenuTrigger,
} from "~/components/ui/menu";
import {
  Sidebar,
  SidebarContent,
  SidebarFooter,
  SidebarGroup,
  SidebarGroupLabel,
  SidebarHeader,
  SidebarMenu,
  SidebarMenuButton,
  SidebarMenuItem,
  SidebarMenuSkeleton,
} from "~/components/ui/sidebar";
import { useSidebar } from "~/components/ui/sidebar-context";
import { Skeleton } from "~/components/ui/skeleton";
import { Account } from "./account";
import type { AccountActions } from "./AccountDrawer";
import { AccountFace } from "./AccountFace";
import { isLiveTv } from "./HeaderPlaces";
import { libraryIcon } from "./libraryIcon";
import {
  hasTwin,
  type LibraryRowActions,
  rowKey,
  SidebarAll,
  type SidebarAllProps,
  SidebarLibraryItem,
} from "./SidebarAll";
import { useSteady } from "./useSteady";

const settingsIcons: Readonly<Record<SettingsPage, LucideIcon>> = {
  appearance: Palette,
  playback: MonitorPlay,
  account: CircleUserRound,
};

export interface AppSidebarProps extends SidebarAllProps, AccountActions {
  /** What this browser calls Home's server until it has answered. */
  readonly serverName?: string | undefined;
  /** Pinned libraries on any server, in Plex order; nothing until they are known. */
  readonly pins: readonly LibraryRow[] | undefined;
  /** The server whose Live TV is one press away, if one of them has it. */
  readonly liveTvOn?: string | undefined;
  readonly onNavigate: (destination: Destination) => void;
  readonly onOpenWatchlist: () => void;
  readonly onSettings: (page: SettingsPage) => void;
}

export function AppSidebar({
  session,
  userName,
  server,
  serverName = server?.name,
  servers,
  homeUsers,
  onSwitchProfile,
  onSwitchServer,
  groups,
  pins,
  current,
  pinning,
  liveTvOn,
  onNavigate,
  onOpenWatchlist,
  onOpenServerSection,
  onOpenLiveTv,
  onTogglePin,
  onRetryServer,
  onSettings,
  onOpenServer,
  onSignOut,
}: AppSidebarProps) {
  const [page, setPage] = useState<"main" | "all">("main");
  const { isMobile, setOpenMobile } = useSidebar();
  const closeMobile = () => setOpenMobile(false);
  const rowActions: LibraryRowActions = {
    current,
    pinning,
    onTogglePin,
    onOpenServerSection: (machineIdentifier, sectionKey) => {
      closeMobile();
      onOpenServerSection(machineIdentifier, sectionKey);
    },
  };

  return (
    <Sidebar variant="inset" collapsible="offcanvas">
      <SidebarHeader>
        <SidebarMenu>
          <SidebarMenuItem>
            <SidebarMenuButton
              size="lg"
              render={
                <a
                  href={Route.format(Route.home)}
                  onClick={(event) =>
                    InAppLink.follow(event, () => {
                      closeMobile();
                      onNavigate("Home");
                    })
                  }
                />
              }
            >
              <div className="text-foreground flex aspect-square size-8 items-center justify-center rounded-lg">
                <Command className="size-6" />
              </div>
              <div className="grid flex-1 text-left text-sm leading-tight">
                <span className="truncate font-medium">Multiplex</span>
                {serverName === undefined ? (
                  <Skeleton className="mt-1 h-3 w-16 rounded" />
                ) : (
                  <span className="web-account__server text-sidebar-muted-foreground truncate text-xs">
                    {serverName}
                  </span>
                )}
              </div>
            </SidebarMenuButton>
          </SidebarMenuItem>
        </SidebarMenu>
      </SidebarHeader>

      <SidebarContent>
        {current.kind === "Settings" ? (
          <SidebarGroup>
            <SidebarGroupLabel>Settings</SidebarGroupLabel>
            <SidebarMenu>
              {settingsPages.map(({ page: name, title }) => {
                const Icon = settingsIcons[name];
                return (
                  <SidebarMenuItem key={name}>
                    <SidebarMenuButton
                      isActive={current.page === name}
                      render={
                        <a
                          href={Route.format({ kind: "Settings", page: name })}
                          onClick={(event) =>
                            InAppLink.follow(event, () => {
                              closeMobile();
                              onSettings(name);
                            })
                          }
                        />
                      }
                    >
                      <Icon />
                      <span>{title}</span>
                    </SidebarMenuButton>
                  </SidebarMenuItem>
                );
              })}
              <SidebarMenuItem>
                <SidebarMenuButton
                  render={
                    <a
                      href={Route.format(Route.home)}
                      onClick={(event) =>
                        InAppLink.follow(event, () => {
                          closeMobile();
                          onNavigate("Home");
                        })
                      }
                    />
                  }
                >
                  <ArrowLeft />
                  <span>Back to Multiplex</span>
                </SidebarMenuButton>
              </SidebarMenuItem>
            </SidebarMenu>
          </SidebarGroup>
        ) : page === "main" ? (
          <SidebarGroup>
            <SidebarMenu>
              <SidebarMenuItem>
                <SidebarMenuButton
                  isActive={current.kind === "Home"}
                  render={
                    <a
                      href={Route.format(Route.home)}
                      onClick={(event) =>
                        InAppLink.follow(event, () => {
                          closeMobile();
                          onNavigate("Home");
                        })
                      }
                    />
                  }
                >
                  <Home />
                  <span>Home</span>
                </SidebarMenuButton>
              </SidebarMenuItem>

              <PlaceRow
                route={{ kind: "Watchlist" }}
                isActive={current.kind === "Watchlist"}
                icon={Bookmark}
                name="Watchlist"
                onOpen={() => {
                  closeMobile();
                  onOpenWatchlist();
                }}
              />

              {pins === undefined ? <ComingRows /> : null}
              {pins?.map((row) => (
                <SidebarLibraryItem
                  key={rowKey(row)}
                  row={row}
                  namesServer={hasTwin(row, pins)}
                  {...rowActions}
                />
              ))}

              {liveTvOn === undefined ? null : (
                <PlaceRow
                  route={{ kind: "Library", media: "liveTv", server: liveTvOn }}
                  isActive={isLiveTv(current)}
                  icon={libraryIcon("liveTv")}
                  name="Live TV"
                  onOpen={() => {
                    closeMobile();
                    onOpenLiveTv(liveTvOn);
                  }}
                />
              )}

              <SidebarMenuItem>
                <SidebarMenuButton onClick={() => setPage("all")}>
                  <MoreHorizontal />
                  <span>More</span>
                </SidebarMenuButton>
              </SidebarMenuItem>
            </SidebarMenu>
          </SidebarGroup>
        ) : (
          <>
            <SidebarGroup>
              <SidebarMenu>
                <SidebarMenuItem>
                  <SidebarMenuButton onClick={() => setPage("main")}>
                    <ArrowLeft />
                    <span>Back</span>
                  </SidebarMenuButton>
                </SidebarMenuItem>
              </SidebarMenu>
            </SidebarGroup>

            {pins === undefined ? (
              <SidebarGroup>
                <SidebarMenu>
                  <ComingRows />
                </SidebarMenu>
              </SidebarGroup>
            ) : null}
            <SidebarAll
              groups={groups}
              onOpenLiveTv={(machineIdentifier) => {
                closeMobile();
                onOpenLiveTv(machineIdentifier);
              }}
              onRetryServer={onRetryServer}
              {...rowActions}
            />
          </>
        )}
      </SidebarContent>

      <SidebarFooter>
        <SidebarMenu>
          <SidebarMenuItem>
            <AccountMenu
              session={session}
              userName={userName}
              server={server}
              servers={servers}
              homeUsers={homeUsers}
              // Over the sidebar, not over what is on the page.
              side={isMobile ? "bottom" : "top"}
              onSwitchProfile={onSwitchProfile}
              onSwitchServer={onSwitchServer}
              onSettings={() => {
                closeMobile();
                onSettings("appearance");
              }}
              onOpenServer={
                onOpenServer &&
                (() => {
                  closeMobile();
                  onOpenServer();
                })
              }
              onSignOut={onSignOut}
            />
          </SidebarMenuItem>
        </SidebarMenu>
      </SidebarFooter>
    </Sidebar>
  );
}

/** A place of its own, beside the libraries. */
function PlaceRow(props: {
  readonly route: Route;
  readonly isActive: boolean;
  readonly icon: LucideIcon;
  readonly name: string;
  readonly onOpen: () => void;
}) {
  const { icon: Icon } = props;
  return (
    <SidebarMenuItem>
      <SidebarMenuButton
        isActive={props.isActive}
        render={
          <a
            href={Route.format(props.route)}
            onClick={(event) => InAppLink.follow(event, props.onOpen)}
          />
        }
      >
        <Icon />
        <span>{props.name}</span>
      </SidebarMenuButton>
    </SidebarMenuItem>
  );
}

/** The libraries that are pinned, while nobody knows which. */
const ComingRows = () =>
  ["one", "two", "three"].map((row) => (
    <SidebarMenuItem key={row}>
      <SidebarMenuSkeleton showIcon />
    </SidebarMenuItem>
  ));

/** The account at the foot of the sidebar: who it is, its profiles and servers, and Settings. */
function AccountMenu(
  props: AccountActions & {
    readonly side: "top" | "bottom";
    readonly onSettings: () => void;
  },
) {
  const { session, userName, server } = props;
  const [isOpen, setOpen] = useState(false);
  const servers = useSteady(props.servers, isOpen);
  const homeUsers = useSteady(props.homeUsers, isOpen);
  const switching = useProfileSwitch(props.onSwitchProfile);
  const name = session?.user.title ?? userName;
  const plan = session && Account.plan(session.user);
  const nameLine =
    name === undefined ? (
      <Skeleton className="my-0.5 h-3.5 w-24 rounded" />
    ) : (
      <span className="truncate font-medium">{name}</span>
    );
  const face = (fallbackClassName: string) => (
    <AccountFace
      session={session}
      name={userName}
      className="size-8 rounded-lg"
      fallbackClassName={fallbackClassName}
    />
  );
  return (
    <>
      <Menu open={isOpen} onOpenChange={setOpen}>
        <MenuTrigger
          render={
            <SidebarMenuButton
              size="lg"
              aria-label={name === undefined ? "Your account" : undefined}
              className="data-popup-open:bg-sidebar-accent data-popup-open:text-sidebar-accent-foreground"
            />
          }
        >
          {face("bg-background rounded-lg border")}
          <div className="grid flex-1 text-left text-sm leading-tight">
            {nameLine}
            {session === undefined ? (
              <Skeleton className="my-0.5 h-3 w-32 rounded" />
            ) : (
              <span className="text-sidebar-muted-foreground truncate text-xs">
                {Account.detail(session.user)}
              </span>
            )}
          </div>
          <ChevronsUpDown className="ml-auto size-4" />
        </MenuTrigger>
        <MenuPopup
          className="w-(--anchor-width) min-w-56"
          side={props.side}
          align="start"
          sideOffset={4}
        >
          <MenuGroup>
            <MenuGroupLabel className="p-0 font-normal">
              <div className="flex items-center gap-2 px-2 py-1.5 text-left text-sm">
                {face("rounded-lg")}
                <div className="text-popover-foreground grid flex-1 text-left text-sm leading-tight">
                  {nameLine}
                  {plan === undefined ? null : (
                    <span className="text-muted-foreground truncate text-xs">{plan}</span>
                  )}
                </div>
              </div>
            </MenuGroupLabel>
          </MenuGroup>
          <MenuSeparator />
          {homeUsers.length > 1 ? (
            <MenuSub>
              <MenuSubTrigger>
                <Users />
                <span className="shrink-0">Switch Profile</span>
                <span className="text-muted-foreground min-w-0 flex-1 truncate text-right text-xs">
                  {homeUsers.length} profiles
                </span>
              </MenuSubTrigger>
              <MenuSubPopup className="max-h-[60vh] min-w-48">
                {homeUsers.map((user) => (
                  <MenuCheckboxItem
                    key={user.id}
                    checked={user.id === session?.user.id}
                    closeOnClick
                    onClick={() => user.id === session?.user.id || switching.choose(user)}
                  >
                    <span className="flex min-w-0 items-center gap-2">
                      <ProfileFace user={user} />
                      <span className="truncate">{HomeProfile.label(user)}</span>
                      {user.protected ? (
                        <span className="text-muted-foreground ml-auto text-xs">PIN</span>
                      ) : null}
                    </span>
                  </MenuCheckboxItem>
                ))}
              </MenuSubPopup>
            </MenuSub>
          ) : null}
          {servers.length > 1 ? (
            <MenuSub>
              <MenuSubTrigger>
                <ArrowLeftRight />
                <span className="shrink-0">Switch Server</span>
                <span className="text-muted-foreground min-w-0 flex-1 truncate text-right text-xs">
                  {server?.name}
                </span>
              </MenuSubTrigger>
              <MenuSubPopup className="max-h-[60vh] min-w-48">
                {servers.map((entry) => (
                  <MenuCheckboxItem
                    key={entry.machineIdentifier}
                    checked={entry.machineIdentifier === server?.machineIdentifier}
                    closeOnClick
                    onClick={() => props.onSwitchServer(entry.machineIdentifier)}
                  >
                    <span className="grid leading-tight">
                      <span className="truncate">{entry.name}</span>
                      <span className="text-muted-foreground text-xs">
                        {Account.serverDetail(entry)}
                      </span>
                    </span>
                  </MenuCheckboxItem>
                ))}
              </MenuSubPopup>
            </MenuSub>
          ) : null}
          {props.onOpenServer === undefined ? null : (
            <MenuItem onClick={props.onOpenServer}>
              <Server />
              Server
            </MenuItem>
          )}
          <MenuItem onClick={props.onSettings}>
            <Settings />
            Settings
          </MenuItem>
          <MenuSeparator />
          <MenuItem onClick={props.onSignOut}>
            <LogOut />
            Sign Out
          </MenuItem>
        </MenuPopup>
      </Menu>
      <PinDialog switching={switching} />
    </>
  );
}
