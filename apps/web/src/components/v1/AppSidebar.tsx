import {
  ArrowLeft,
  ChevronsUpDown,
  Command,
  Home,
  LogOut,
  type LucideIcon,
  MonitorPlay,
  MoreHorizontal,
  Palette,
  Settings,
} from "lucide-react";
import { useState } from "react";
import { InAppLink } from "~/app/inAppLink";
import { type Destination, Route, type SettingsPage, settingsPages } from "~/app/router";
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
  SidebarGroupLabel,
  SidebarHeader,
  SidebarMenu,
  SidebarMenuButton,
  SidebarMenuItem,
} from "~/components/ui/sidebar";
import { useSidebar } from "~/components/ui/sidebar-context";
import { Account, type AccountLink } from "./account";
import {
  hasTwin,
  type LibraryRowActions,
  rowKey,
  SidebarAll,
  type SidebarAllProps,
  SidebarLibraryItem,
} from "./SidebarAll";

const settingsIcons: Readonly<Record<SettingsPage, LucideIcon>> = {
  appearance: Palette,
  playback: MonitorPlay,
};

export interface AppSidebarProps extends SidebarAllProps {
  readonly session: Session;
  /** Home's. */
  readonly server: VerifiedServer;
  /** Pinned libraries on any server, in Plex order. */
  readonly pins: readonly LibraryRow[];
  readonly onNavigate: (destination: Destination) => void;
  readonly onSettings: (page: SettingsPage) => void;
  readonly onSignOut: () => void;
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

  const avatarUrl = Account.avatar(session.user);
  const userInitials = Account.initials(session.user.title);
  const subscription = Account.subscription(session.user);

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

              {pins.map((row) => (
                <SidebarLibraryItem
                  key={rowKey(row)}
                  row={row}
                  namesServer={hasTwin(row, pins)}
                  {...rowActions}
                />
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
                  <AvatarFallback className="bg-background rounded-lg border">
                    {userInitials}
                  </AvatarFallback>
                </Avatar>
                <div className="grid flex-1 text-left text-sm leading-tight">
                  <span className="truncate font-medium">{session.user.title}</span>
                  <span className="text-sidebar-muted-foreground truncate text-xs">
                    {Account.detail(session.user)}
                  </span>
                </div>
                <ChevronsUpDown className="ml-auto size-4" />
              </MenuTrigger>
              <MenuPopup
                className="w-(--anchor-width) min-w-56"
                // Over the sidebar, not over what is on the page.
                side={isMobile ? "bottom" : "top"}
                align="start"
                sideOffset={4}
              >
                <MenuGroup>
                  <MenuGroupLabel className="p-0 font-normal">
                    <div className="flex items-center gap-2 px-2 py-1.5 text-left text-sm">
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
                          {Account.detail(session.user)}
                        </span>
                      </div>
                    </div>
                  </MenuGroupLabel>
                </MenuGroup>
                <MenuSeparator />
                <PlexLink {...subscription} />
                <MenuSeparator />
                <MenuGroup>
                  {Account.links.map((link) => (
                    <PlexLink key={link.href} {...link} />
                  ))}
                </MenuGroup>
                <MenuSeparator />
                <MenuItem
                  onClick={() => {
                    closeMobile();
                    onSettings("appearance");
                  }}
                >
                  <Settings />
                  Settings
                </MenuItem>
                <MenuSeparator />
                <MenuItem onClick={onSignOut}>
                  <LogOut />
                  Sign Out
                </MenuItem>
              </MenuPopup>
            </Menu>
          </SidebarMenuItem>
        </SidebarMenu>
      </SidebarFooter>
    </Sidebar>
  );
}

function PlexLink({ label, href, icon: Icon }: AccountLink) {
  return (
    <MenuItem render={<a href={href} target="_blank" rel="noopener noreferrer" />}>
      <Icon />
      {label}
    </MenuItem>
  );
}
