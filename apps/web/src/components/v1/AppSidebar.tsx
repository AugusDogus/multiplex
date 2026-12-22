import {
  ArrowLeft,
  BadgeCheck,
  Bell,
  ChevronsUpDown,
  Command,
  CreditCard,
  Film,
  Home,
  Image as ImageIcon,
  LogOut,
  MoreHorizontal,
  Music,
  Pin,
  PinOff,
  Radio,
  Server,
  Settings,
  Sparkles,
  Tv,
  Users,
} from "lucide-react";
import { useState } from "react";
import type { Destination } from "~/app/Header";
import { InAppLink } from "~/app/inAppLink";
import { Route } from "~/app/router";
import type { Session } from "~/client/auth";
import type { VerifiedServer } from "~/client/discovery";
import type { Channel, Library, MediaKind } from "~/client/library";
import type { PinnedSource } from "~/client/pinnedSources";
import { Avatar, AvatarFallback, AvatarImage } from "~/components/ui/avatar";
import {
  Menu,
  MenuGroup,
  MenuGroupLabel,
  MenuItem,
  MenuPopup,
  MenuSeparator,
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
  SidebarMenuAction,
  SidebarMenuButton,
  SidebarMenuItem,
} from "~/components/ui/sidebar";
import { useSidebar } from "~/components/ui/sidebar-context";
import { Spinner } from "~/components/ui/spinner";

export interface AppSidebarProps {
  readonly session: Session;
  readonly server: VerifiedServer;
  readonly servers: readonly VerifiedServer[];
  readonly libraries: readonly Library[];
  readonly channels: readonly Channel[];
  readonly pinned: readonly PinnedSource[];
  readonly current: Route;
  readonly pinningKey: string | null;
  readonly onNavigate: (destination: Destination) => void;
  readonly onOpenSection: (sectionKey: string) => void;
  readonly onOpenServerSection: (machineIdentifier: string, sectionKey: string) => void;
  readonly onOpenLiveTv: () => void;
  readonly onTogglePin: (library: Library, pinned: boolean) => void;
  readonly onUnpinSource: (source: PinnedSource) => void;
  readonly onSwitchServer: (machineIdentifier: string) => void;
  readonly onSettings: () => void;
  readonly onSignOut: () => void;
}

function sourceIcon(kindOrType: MediaKind | string | undefined) {
  switch (kindOrType) {
    case "movies":
    case "movie":
      return Film;
    case "tv":
    case "show":
      return Tv;
    case "music":
    case "artist":
      return Music;
    case "liveTv":
      return Radio;
    case "photos":
    case "photo":
      return ImageIcon;
    default:
      return Film;
  }
}

function initials(name: string): string {
  return (
    name
      .split(/\s+/)
      .filter(Boolean)
      .slice(0, 2)
      .map((part) => part[0]?.toUpperCase() ?? "")
      .join("") || "U"
  );
}

function safeAvatarUrl(url: string | undefined): string | undefined {
  if (!url) return undefined;
  try {
    const parsed = new URL(url);
    return parsed.protocol === "https:" ? parsed.href : undefined;
  } catch {
    return undefined;
  }
}

export function AppSidebar({
  session,
  server,
  servers,
  libraries,
  channels,
  pinned,
  current,
  pinningKey,
  onNavigate,
  onOpenSection,
  onOpenServerSection,
  onOpenLiveTv,
  onTogglePin,
  onUnpinSource,
  onSwitchServer,
  onSettings,
  onSignOut,
}: AppSidebarProps) {
  const [page, setPage] = useState<"main" | "all">("main");
  const { isMobile, setOpenMobile } = useSidebar();
  const pinnedKeys = new Set(
    pinned
      .filter((entry) => entry.machineIdentifier === server.machineIdentifier)
      .map((entry) => entry.directoryID),
  );
  const serverIds = new Set(servers.map((entry) => entry.machineIdentifier));
  const visiblePins = pinned.filter((entry) => {
    if (!serverIds.has(entry.machineIdentifier)) return false;
    if (entry.machineIdentifier === server.machineIdentifier) {
      const lib = libraries.find((candidate) => candidate.section.key === entry.directoryID);
      return lib !== undefined && lib.items.length > 0;
    }
    return true;
  });
  const closeMobile = () => setOpenMobile(false);

  const nonEmptyLibraries = libraries.filter((lib) => lib.items.length > 0);
  const avatarUrl = safeAvatarUrl(session.user.thumb);
  const userInitials = initials(session.user.title);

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
                <span className="web-account__server text-sidebar-muted-foreground truncate text-xs">
                  {server.name}
                </span>
              </div>
            </SidebarMenuButton>
          </SidebarMenuItem>
        </SidebarMenu>
      </SidebarHeader>

      <SidebarContent>
        {page === "main" ? (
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

              {visiblePins.map((pin) => {
                const isCurrentServer = pin.machineIdentifier === server.machineIdentifier;
                const lib = isCurrentServer
                  ? libraries.find((entry) => entry.section.key === pin.directoryID)
                  : undefined;
                const title = lib?.section.title ?? pin.title ?? `Library ${pin.directoryID}`;
                const Icon = sourceIcon(lib?.kind ?? pin.sourceType);
                const isActive =
                  isCurrentServer &&
                  current.kind === "Section" &&
                  current.sectionKey === pin.directoryID;
                const isPending = pinningKey === pin.directoryID;
                return (
                  <SidebarMenuItem key={`${pin.machineIdentifier}:${pin.directoryID}`}>
                    <SidebarMenuButton
                      isActive={isActive}
                      render={
                        <a
                          href={Route.format({ kind: "Section", sectionKey: pin.directoryID })}
                          onClick={(event) =>
                            InAppLink.follow(event, () => {
                              closeMobile();
                              if (isCurrentServer) onOpenSection(pin.directoryID);
                              else onOpenServerSection(pin.machineIdentifier, pin.directoryID);
                            })
                          }
                        />
                      }
                    >
                      <Icon />
                      <span className="truncate">{title}</span>
                    </SidebarMenuButton>
                    <SidebarMenuAction
                      showOnHover
                      disabled={isPending}
                      aria-label={`Unpin ${title}`}
                      title={`Unpin ${title}`}
                      onClick={() => (lib ? onTogglePin(lib, true) : onUnpinSource(pin))}
                    >
                      {isPending ? (
                        <Spinner className="size-3.5" />
                      ) : (
                        <PinOff className="size-3.5" />
                      )}
                    </SidebarMenuAction>
                  </SidebarMenuItem>
                );
              })}

              {channels.length > 0 ? (
                <SidebarMenuItem>
                  <SidebarMenuButton
                    isActive={current.kind === "Library" && current.media === "liveTv"}
                    render={
                      <a
                        href={Route.format({ kind: "Library", media: "liveTv" })}
                        onClick={(event) =>
                          InAppLink.follow(event, () => {
                            closeMobile();
                            onOpenLiveTv();
                          })
                        }
                      />
                    }
                  >
                    <Radio />
                    <span>Live TV</span>
                  </SidebarMenuButton>
                </SidebarMenuItem>
              ) : null}

              <SidebarMenuItem>
                <SidebarMenuButton
                  data-nav="rooms"
                  isActive={current.kind === "Rooms" || current.kind === "Room"}
                  render={
                    <a
                      href={Route.format({ kind: "Rooms" })}
                      onClick={(event) =>
                        InAppLink.follow(event, () => {
                          closeMobile();
                          onNavigate("Rooms");
                        })
                      }
                    />
                  }
                >
                  <Users />
                  <span>Watch Together</span>
                </SidebarMenuButton>
              </SidebarMenuItem>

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

            <SidebarGroup>
              <SidebarGroupLabel>{server.name}</SidebarGroupLabel>
              <SidebarMenu>
                {nonEmptyLibraries.map((lib) => {
                  const Icon = sourceIcon(lib.kind);
                  const isPinned = pinnedKeys.has(lib.section.key);
                  const isActive =
                    current.kind === "Section" && current.sectionKey === lib.section.key;
                  const isPending = pinningKey === lib.section.key;
                  return (
                    <SidebarMenuItem key={lib.section.key}>
                      <SidebarMenuButton
                        isActive={isActive}
                        render={
                          <a
                            href={Route.format({ kind: "Section", sectionKey: lib.section.key })}
                            onClick={(event) =>
                              InAppLink.follow(event, () => {
                                closeMobile();
                                onOpenSection(lib.section.key);
                              })
                            }
                          />
                        }
                      >
                        <Icon />
                        <span>{lib.section.title}</span>
                      </SidebarMenuButton>
                      <SidebarMenuAction
                        disabled={isPending}
                        aria-label={
                          isPinned ? `Unpin ${lib.section.title}` : `Pin ${lib.section.title}`
                        }
                        title={isPinned ? `Unpin ${lib.section.title}` : `Pin ${lib.section.title}`}
                        className={isPinned ? "text-primary" : "text-muted-foreground"}
                        onClick={() => onTogglePin(lib, isPinned)}
                      >
                        {isPending ? (
                          <Spinner className="size-3.5" />
                        ) : isPinned ? (
                          <PinOff className="size-3.5" />
                        ) : (
                          <Pin className="size-3.5" />
                        )}
                      </SidebarMenuAction>
                    </SidebarMenuItem>
                  );
                })}
                {channels.length > 0 ? (
                  <SidebarMenuItem>
                    <SidebarMenuButton
                      isActive={current.kind === "Library" && current.media === "liveTv"}
                      render={
                        <a
                          href={Route.format({ kind: "Library", media: "liveTv" })}
                          onClick={(event) =>
                            InAppLink.follow(event, () => {
                              closeMobile();
                              onOpenLiveTv();
                            })
                          }
                        />
                      }
                    >
                      <Radio />
                      <span>Live TV</span>
                    </SidebarMenuButton>
                  </SidebarMenuItem>
                ) : null}
              </SidebarMenu>
            </SidebarGroup>

            {servers.length > 1 ? (
              <SidebarGroup>
                <SidebarGroupLabel>Other Servers</SidebarGroupLabel>
                <SidebarMenu>
                  {servers
                    .filter((entry) => entry.machineIdentifier !== server.machineIdentifier)
                    .map((entry) => (
                      <SidebarMenuItem key={entry.machineIdentifier}>
                        <SidebarMenuButton
                          onClick={() => {
                            closeMobile();
                            onSwitchServer(entry.machineIdentifier);
                          }}
                        >
                          <Server />
                          <span>{entry.name}</span>
                        </SidebarMenuButton>
                      </SidebarMenuItem>
                    ))}
                </SidebarMenu>
              </SidebarGroup>
            ) : null}
          </>
        )}
      </SidebarContent>

      <SidebarFooter>
        <SidebarMenu>
          <SidebarMenuItem>
            <Menu>
              <MenuTrigger
                render={
                  <SidebarMenuButton
                    size="lg"
                    className="data-popup-open:bg-sidebar-accent data-popup-open:text-sidebar-accent-foreground"
                  />
                }
              >
                <Avatar className="size-8 rounded-lg">
                  {avatarUrl ? <AvatarImage src={avatarUrl} alt={session.user.title} /> : null}
                  <AvatarFallback className="rounded-lg">{userInitials}</AvatarFallback>
                </Avatar>
                <div className="grid flex-1 text-left text-sm leading-tight">
                  <span className="truncate font-medium">{session.user.title}</span>
                  <span className="text-sidebar-muted-foreground truncate text-xs">
                    {session.user.username}
                  </span>
                </div>
                <ChevronsUpDown className="ml-auto size-4" />
              </MenuTrigger>
              <MenuPopup
                className="w-(--anchor-width) min-w-56"
                side={isMobile ? "bottom" : "right"}
                align="end"
                sideOffset={4}
              >
                <MenuGroup>
                  <MenuGroupLabel className="p-0 font-normal">
                    <div className="flex items-center gap-2 px-1 py-1.5 text-left text-sm">
                      <Avatar className="size-8 rounded-lg">
                        {avatarUrl ? (
                          <AvatarImage src={avatarUrl} alt={session.user.title} />
                        ) : null}
                        <AvatarFallback className="rounded-lg">{userInitials}</AvatarFallback>
                      </Avatar>
                      <div className="grid flex-1 text-left text-sm leading-tight">
                        <span className="text-popover-foreground truncate font-medium">
                          {session.user.title}
                        </span>
                        <span className="text-muted-foreground truncate text-xs">
                          {session.user.username}
                        </span>
                      </div>
                    </div>
                  </MenuGroupLabel>
                </MenuGroup>
                <MenuSeparator />
                <MenuGroup>
                  <MenuItem
                    render={
                      <a
                        href="https://clients.plex.tv/subscription"
                        target="_blank"
                        rel="noopener noreferrer"
                      />
                    }
                  >
                    <Sparkles />
                    Plex Subscription
                  </MenuItem>
                </MenuGroup>
                <MenuSeparator />
                <MenuGroup>
                  <MenuItem
                    render={
                      <a
                        href="https://app.plex.tv/desktop/#!/settings/account"
                        target="_blank"
                        rel="noopener noreferrer"
                      />
                    }
                  >
                    <BadgeCheck />
                    Account
                  </MenuItem>
                  <MenuItem
                    render={
                      <a
                        href="https://clients.plex.tv/users/payments"
                        target="_blank"
                        rel="noopener noreferrer"
                      />
                    }
                  >
                    <CreditCard />
                    Billing
                  </MenuItem>
                  <MenuItem
                    render={
                      <a
                        href="https://app.plex.tv/desktop/#!/settings/notifications"
                        target="_blank"
                        rel="noopener noreferrer"
                      />
                    }
                  >
                    <Bell />
                    Notifications
                  </MenuItem>
                </MenuGroup>
                <MenuSeparator />
                <MenuItem
                  onClick={() => {
                    closeMobile();
                    onSettings();
                  }}
                >
                  <Settings />
                  Settings
                </MenuItem>
                <MenuSeparator />
                <MenuItem onClick={onSignOut}>
                  <LogOut />
                  Log out
                </MenuItem>
              </MenuPopup>
            </Menu>
          </SidebarMenuItem>
        </SidebarMenu>
      </SidebarFooter>
    </Sidebar>
  );
}
