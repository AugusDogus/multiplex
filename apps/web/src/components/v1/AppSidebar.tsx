import {
  ArrowLeft,
  BadgeCheck,
  Bell,
  ChevronsUpDown,
  Command,
  CreditCard,
  Home,
  LogOut,
  MoreHorizontal,
  Settings,
  Sparkles,
} from "lucide-react";
import { useState } from "react";
import type { Destination } from "~/app/Header";
import { InAppLink } from "~/app/inAppLink";
import { Route } from "~/app/router";
import type { LibraryRow } from "~/app/serverLibraries";
import type { Session } from "~/client/auth";
import type { VerifiedServer } from "~/client/discovery";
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
  SidebarHeader,
  SidebarMenu,
  SidebarMenuButton,
  SidebarMenuItem,
} from "~/components/ui/sidebar";
import { useSidebar } from "~/components/ui/sidebar-context";
import {
  type LibraryRowActions,
  rowKey,
  SidebarAll,
  type SidebarAllProps,
  SidebarLibraryItem,
} from "./SidebarAll";

export interface AppSidebarProps extends SidebarAllProps {
  readonly session: Session;
  readonly server: VerifiedServer;
  /** Pinned libraries on any server, in Plex order. */
  readonly pins: readonly LibraryRow[];
  readonly onNavigate: (destination: Destination) => void;
  readonly onSettings: () => void;
  readonly onSignOut: () => void;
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
  groups,
  pins,
  current,
  pinning,
  onNavigate,
  onOpenServerSection,
  onOpenLiveTv,
  onTogglePin,
  onRetryServer,
  onSettings,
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

              {pins.map((row) => (
                <SidebarLibraryItem key={rowKey(row)} row={row} {...rowActions} />
              ))}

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

            <SidebarAll
              groups={groups}
              onOpenLiveTv={() => {
                closeMobile();
                onOpenLiveTv();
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
