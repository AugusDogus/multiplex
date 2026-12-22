import {
  ArrowLeft,
  Check,
  ChevronsUpDown,
  Command,
  Film,
  Home,
  Image as ImageIcon,
  Keyboard,
  LogOut,
  MoreHorizontal,
  Music,
  Palette,
  Pin,
  PinOff,
  Radio,
  Server,
  Tv,
  Users,
} from "lucide-react";
import { useState } from "react";
import type { Destination, PinnedTab } from "~/app/Header";
import { InAppLink } from "~/app/inAppLink";
import { Route } from "~/app/router";
import type { Session } from "~/client/auth";
import type { VerifiedServer } from "~/client/discovery";
import type { Channel, Library, MediaKind } from "~/client/library";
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
  readonly pinned: readonly PinnedTab[];
  readonly current: Route;
  readonly pinningKey: string | null;
  readonly onNavigate: (destination: Destination) => void;
  readonly onOpenSection: (sectionKey: string) => void;
  readonly onOpenLiveTv: () => void;
  readonly onTogglePin: (library: Library, pinned: boolean) => void;
  readonly onSwitchServer: (machineIdentifier: string) => void;
  readonly onSettings: () => void;
  readonly onShortcuts: () => void;
  readonly onSignOut: () => void;
}

function libraryIcon(kind: MediaKind) {
  switch (kind) {
    case "movies":
      return Film;
    case "tv":
      return Tv;
    case "music":
      return Music;
    case "liveTv":
      return Radio;
    case "photos":
      return ImageIcon;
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
  onOpenLiveTv,
  onTogglePin,
  onSwitchServer,
  onSettings,
  onShortcuts,
  onSignOut,
}: AppSidebarProps) {
  const [page, setPage] = useState<"main" | "all">("main");
  const { setOpenMobile } = useSidebar();
  const pinnedKeys = new Set(pinned.map((tab) => tab.sectionKey));
  const closeMobile = () => setOpenMobile(false);

  const nonEmptyLibraries = libraries.filter((lib) => lib.items.length > 0);
  const avatarUrl = safeAvatarUrl(session.user.thumb);

  return (
    <Sidebar variant="inset" collapsible="icon">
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
                <Command className="size-5" />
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
                  tooltip="Home"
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

              {pinned.map((tab) => {
                const lib = libraries.find((entry) => entry.section.key === tab.sectionKey);
                const Icon = libraryIcon(lib?.kind ?? "movies");
                const isActive =
                  current.kind === "Section" && current.sectionKey === tab.sectionKey;
                const isPending = pinningKey === tab.sectionKey;
                return (
                  <SidebarMenuItem key={tab.sectionKey}>
                    <SidebarMenuButton
                      tooltip={tab.title}
                      isActive={isActive}
                      render={
                        <a
                          href={Route.format({ kind: "Section", sectionKey: tab.sectionKey })}
                          onClick={(event) =>
                            InAppLink.follow(event, () => {
                              closeMobile();
                              onOpenSection(tab.sectionKey);
                            })
                          }
                        />
                      }
                    >
                      <Icon />
                      <span>{tab.title}</span>
                    </SidebarMenuButton>
                    {lib ? (
                      <SidebarMenuAction
                        showOnHover
                        aria-label={`Unpin ${tab.title}`}
                        disabled={isPending}
                        onClick={() => onTogglePin(lib, true)}
                      >
                        {isPending ? (
                          <Spinner className="size-3.5" />
                        ) : (
                          <PinOff className="size-3.5" />
                        )}
                      </SidebarMenuAction>
                    ) : null}
                  </SidebarMenuItem>
                );
              })}

              {channels.length > 0 ? (
                <SidebarMenuItem>
                  <SidebarMenuButton
                    tooltip="Live TV"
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
                  tooltip="Watch Together"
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
                <SidebarMenuButton tooltip="More" onClick={() => setPage("all")}>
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
                  const Icon = libraryIcon(lib.kind);
                  const isPinned = pinnedKeys.has(lib.section.key);
                  const isActive =
                    current.kind === "Section" && current.sectionKey === lib.section.key;
                  const isPending = pinningKey === lib.section.key;
                  return (
                    <SidebarMenuItem key={lib.section.key}>
                      <SidebarMenuButton
                        tooltip={lib.section.title}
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
                        aria-label={
                          isPinned ? `Unpin ${lib.section.title}` : `Pin ${lib.section.title}`
                        }
                        disabled={isPending}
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
                      tooltip="Live TV"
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
                <SidebarGroupLabel>Servers</SidebarGroupLabel>
                <SidebarMenu>
                  {servers.map((entry) => {
                    const isCurrent = entry.machineIdentifier === server.machineIdentifier;
                    return (
                      <SidebarMenuItem key={entry.machineIdentifier}>
                        <SidebarMenuButton
                          isActive={isCurrent}
                          onClick={() => {
                            closeMobile();
                            onSwitchServer(entry.machineIdentifier);
                          }}
                        >
                          <Server />
                          <span>{entry.name}</span>
                        </SidebarMenuButton>
                      </SidebarMenuItem>
                    );
                  })}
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
                  <AvatarFallback className="rounded-lg">
                    {initials(session.user.title)}
                  </AvatarFallback>
                </Avatar>
                <div className="grid flex-1 text-left text-sm leading-tight">
                  <span className="truncate font-medium">{session.user.title}</span>
                  <span className="text-sidebar-muted-foreground truncate text-xs">
                    {session.user.username}
                  </span>
                </div>
                <ChevronsUpDown className="ml-auto size-4" />
              </MenuTrigger>
              <MenuPopup side="top" align="start" className="min-w-56">
                <MenuGroup>
                  <MenuGroupLabel>Server</MenuGroupLabel>
                  {servers.map((entry) => {
                    const isCurrent = entry.machineIdentifier === server.machineIdentifier;
                    return (
                      <MenuItem
                        key={entry.machineIdentifier}
                        onClick={() => {
                          closeMobile();
                          onSwitchServer(entry.machineIdentifier);
                        }}
                      >
                        <Server />
                        <span className="flex-1 truncate">{entry.name}</span>
                        {isCurrent ? <Check className="size-4" /> : null}
                      </MenuItem>
                    );
                  })}
                </MenuGroup>
                <MenuSeparator />
                <MenuItem
                  onClick={() => {
                    closeMobile();
                    onSettings();
                  }}
                >
                  <Palette />
                  Appearance & Settings
                </MenuItem>
                <MenuItem
                  onClick={() => {
                    closeMobile();
                    onShortcuts();
                  }}
                >
                  <Keyboard />
                  Keyboard shortcuts
                </MenuItem>
                <MenuSeparator />
                <MenuItem variant="destructive" onClick={onSignOut}>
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
