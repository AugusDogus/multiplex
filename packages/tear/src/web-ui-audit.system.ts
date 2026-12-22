/**
 * Tear DST visual-state harvester for `@multiplex/web`.
 *
 * Runs the real built SPA in headless Chromium against the stress-fixture `@multiplex/emulate`
 * server through Tear's deterministic switch and clock, plus a real `bob` Watch Together peer.
 * Captures every major UI surface, stress text length, open menu/modal, light/dark theme, desktop
 * and mobile viewport, and `env.hold` transient loading/buffering state when `MPX_UI_AUDIT_DIR`
 * is set.
 */
import { assert, choice, env, test, type Choice, type TestAction } from "@anomaly/tear/mbt";
import { emulatorStressHost } from "./hosts/emulator";
import { type PeerAction, type PeerSnapshot, peerHost } from "./hosts/peer";
import {
  type WebAuditAction,
  type WebAuditSnapshot,
  webAuditHost,
  webMobileAuditHost,
} from "./hosts/web-audit";

type Act =
  | { readonly web: WebAuditAction }
  | { readonly mobile: WebAuditAction }
  | { readonly bob: PeerAction }
  | TestAction;

type State = {
  cursor: number;
  held: boolean;
  bobJoined: boolean;
  labels: string[];
};

const hosts = {
  emulator: emulatorStressHost,
  web: webAuditHost,
  mobile: webMobileAuditHost,
  bob: peerHost(),
};

const snapshots = (w: { readonly snapshots: unknown }) =>
  w.snapshots as {
    readonly web?: WebAuditSnapshot;
    readonly mobile?: WebAuditSnapshot;
    readonly bob?: PeerSnapshot;
  };

type AuditStep =
  | { readonly kind: "web"; readonly action: WebAuditAction; readonly label?: string }
  | { readonly kind: "mobile"; readonly action: WebAuditAction; readonly label?: string }
  | { readonly kind: "hold" }
  | { readonly kind: "release" }
  | { readonly kind: "advance"; readonly ms: number }
  | { readonly kind: "bob-join" }
  | { readonly kind: "bob-host" };

const plan: readonly AuditStep[] = [
  // 1. Auth & Sign-in (Dark + Light + Mobile + PIN + Held Skeleton Hydration)
  { kind: "web", action: { kind: "set-theme", theme: "dark" } },
  { kind: "advance", ms: 10 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "01-connect-desktop-dark",
      group: "01-auth-and-loading",
      label: "Sign-in (Desktop 1440 Dark)",
      step: 1,
    },
    label: "auth",
  },
  { kind: "web", action: { kind: "set-theme", theme: "light" } },
  { kind: "advance", ms: 10 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "02-connect-desktop-light",
      group: "01-auth-and-loading",
      label: "Sign-in (Desktop 1440 Light)",
      step: 2,
    },
  },
  { kind: "web", action: { kind: "set-theme", theme: "dark" } },
  { kind: "web", action: { kind: "connect" } },
  { kind: "advance", ms: 500 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "03-linking-pin-dark",
      group: "01-auth-and-loading",
      label: "PIN Link Screen (Desktop Dark)",
      step: 3,
    },
  },
  // Approve PIN, then hold emulator replies mid-hydration to freeze the loading skeleton!
  { kind: "web", action: { kind: "approve" } },
  { kind: "hold" },
  { kind: "advance", ms: 200 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "04-hydrating-held-skeleton",
      group: "01-auth-and-loading",
      label: "Hydration / Loading State (Network Held)",
      step: 4,
    },
    label: "hydrating-skeleton",
  },
  { kind: "release" },
  { kind: "advance", ms: 1500 },

  // 2. Home, Sidebar, Multi-Server More, Account Menu, Command Palette
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "05-home-desktop-dark",
      group: "02-home-and-shell",
      label: "Home (Desktop 1440 Dark, Stress Titles)",
      step: 5,
      crops: [
        { name: "header-search", selector: "header", pad: 4 },
        { name: "sidebar-footer", selector: '[data-slot="sidebar-footer"]', pad: 8 },
      ],
    },
    label: "home-and-chrome",
  },
  { kind: "advance", ms: 10 },
  { kind: "web", action: { kind: "set-theme", theme: "light" } },
  { kind: "advance", ms: 10 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "06-home-desktop-light",
      group: "02-home-and-shell",
      label: "Home (Desktop 1440 Light)",
      step: 6,
    },
  },
  { kind: "web", action: { kind: "set-theme", theme: "dark" } },
  { kind: "web", action: { kind: "open-more" } },
  { kind: "advance", ms: 600 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "07-sidebar-more-servers",
      group: "02-home-and-shell",
      label: "Sidebar More (Multi-Server + Offline NAS Retry)",
      step: 7,
      crops: [{ name: "sidebar", selector: '[data-slot="sidebar-inner"]', pad: 6 }],
    },
  },
  { kind: "web", action: { kind: "close-more" } },
  { kind: "web", action: { kind: "open-account-menu" } },
  { kind: "advance", ms: 250 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "08-sidebar-account-menu",
      group: "02-home-and-shell",
      label: "Sidebar Account Dropdown Open",
      step: 8,
      crops: [{ name: "account-menu", selector: '[role="menu"]', pad: 16 }],
    },
  },
  { kind: "web", action: { kind: "escape" } },
  { kind: "advance", ms: 250 },
  { kind: "web", action: { kind: "toggle-sidebar" } },
  { kind: "advance", ms: 300 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "09-home-sidebar-collapsed",
      group: "02-home-and-shell",
      label: "Home (Sidebar Collapsed)",
      step: 9,
    },
  },
  { kind: "web", action: { kind: "toggle-sidebar" } },
  { kind: "advance", ms: 300 },
  { kind: "web", action: { kind: "open-search", query: "Long" } },
  { kind: "advance", ms: 400 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "10-command-palette-results",
      group: "03-menus-and-dialogs",
      label: "Command Palette (Search Results)",
      step: 10,
      crops: [{ name: "palette", selector: '[role="dialog"]', pad: 12 }],
    },
  },
  { kind: "web", action: { kind: "escape" } },
  { kind: "advance", ms: 250 },

  // 3. Poster Context Menu, Get Info Dialog, Add to Playlist Dialog
  { kind: "web", action: { kind: "open-poster-menu", titlePrefix: "The Extremely Long" } },
  { kind: "advance", ms: 250 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "11-poster-context-menu",
      group: "03-menus-and-dialogs",
      label: "Poster Context Menu (Partial-Watch CW Item)",
      step: 11,
      crops: [{ name: "context-menu", selector: '[role="menu"]', pad: 16 }],
    },
  },
  { kind: "web", action: { kind: "click-menu-item", label: "Get Info" } },
  { kind: "advance", ms: 350 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "12-media-info-dialog",
      group: "03-menus-and-dialogs",
      label: "Media Get Info Dialog",
      step: 12,
      crops: [{ name: "info-dialog", selector: '[role="dialog"]', pad: 12 }],
    },
  },
  { kind: "web", action: { kind: "escape" } },
  { kind: "advance", ms: 250 },
  { kind: "web", action: { kind: "open-poster-menu", titlePrefix: "The Extremely Long" } },
  { kind: "advance", ms: 250 },
  { kind: "web", action: { kind: "click-menu-item", label: "Add to Playlist" } },
  { kind: "advance", ms: 350 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "13-add-to-playlist-dialog",
      group: "03-menus-and-dialogs",
      label: "Add to Playlist Dialog",
      step: 13,
      crops: [{ name: "playlist-dialog", selector: '[role="dialog"]', pad: 12 }],
    },
  },
  { kind: "web", action: { kind: "escape" } },
  { kind: "advance", ms: 250 },

  // 4. Library Views (Recommended, Library Grid, Collections, Playlists) & Detail Pages
  { kind: "web", action: { kind: "open-library", label: "Movies" } },
  { kind: "advance", ms: 600 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "14-library-movies-recommended",
      group: "04-library-and-detail",
      label: "Movies · Recommended",
      step: 14,
      crops: [{ name: "pivot-tabs", selector: '[aria-label="Library views"]', pad: 12 }],
    },
    label: "library-and-detail",
  },
  { kind: "advance", ms: 10 },
  { kind: "web", action: { kind: "open-pivot", label: "Library" } },
  { kind: "advance", ms: 400 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "15-library-movies-grid",
      group: "04-library-and-detail",
      label: "Movies · Library Grid (1-char + 115-char + Watched)",
      step: 15,
    },
  },
  { kind: "advance", ms: 10 },
  { kind: "web", action: { kind: "open-pivot", label: "Collections" } },
  { kind: "advance", ms: 400 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "16-library-movies-collections",
      group: "04-library-and-detail",
      label: "Movies · Collections",
      step: 16,
    },
  },
  { kind: "advance", ms: 10 },
  { kind: "web", action: { kind: "open-pivot", label: "Playlists" } },
  { kind: "advance", ms: 400 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "17-library-movies-playlists",
      group: "04-library-and-detail",
      label: "Movies · Playlists",
      step: 17,
    },
  },
  { kind: "web", action: { kind: "open-pivot", label: "Library" } },
  { kind: "advance", ms: 300 },
  { kind: "web", action: { kind: "open-detail", titlePrefix: "The Extremely Long" } },
  { kind: "advance", ms: 600 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "18-detail-movie-long",
      group: "04-library-and-detail",
      label: "Movie Detail (115-char Title, Partial Progress)",
      step: 18,
    },
  },

  // 5. Player Chrome + Settings Popover + 1:1 Corner Crops + Held Buffering Fault State
  { kind: "web", action: { kind: "play-from-detail" } },
  { kind: "advance", ms: 1000 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "19-player-solo-long-title",
      group: "05-player-and-together",
      label: "Player (115-char Title, Controls Visible)",
      step: 19,
      crops: [
        { name: "top-left", region: "top-left", width: 520, height: 120 },
        { name: "top-right", region: "top-right", width: 220, height: 120 },
        { name: "bottom-center", region: "bottom-center", width: 420, height: 130 },
        { name: "bottom-right", region: "bottom-right", width: 340, height: 130 },
      ],
    },
    label: "player-and-fault",
  },
  { kind: "web", action: { kind: "open-player-settings" } },
  { kind: "advance", ms: 250 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "20-player-settings-popover",
      group: "05-player-and-together",
      label: "Player Settings Popover Open",
      step: 20,
      crops: [{ name: "settings-panel", region: "bottom-right", width: 460, height: 420 }],
    },
  },
  { kind: "web", action: { kind: "escape" } },
  { kind: "advance", ms: 250 },
  { kind: "web", action: { kind: "close-player" } },
  { kind: "advance", ms: 400 },

  // 6. TV Show Detail + Watch Together Invite + Lobby with Bob + Home Watch Together Row
  { kind: "web", action: { kind: "open-library", label: "TV Shows" } },
  { kind: "advance", ms: 500 },
  { kind: "web", action: { kind: "open-pivot", label: "Library" } },
  { kind: "advance", ms: 400 },
  { kind: "web", action: { kind: "open-detail", titlePrefix: "Chronicles of the Intergalactic" } },
  { kind: "advance", ms: 600 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "21-detail-show-long",
      group: "04-library-and-detail",
      label: "TV Show Detail (Long Show + Long Episode Titles)",
      step: 21,
    },
  },
  { kind: "web", action: { kind: "open-home" } },
  { kind: "advance", ms: 500 },
  { kind: "web", action: { kind: "watch-together" } },
  { kind: "advance", ms: 400 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "22-watch-together-invite",
      group: "05-player-and-together",
      label: "Watch Together Friend Invite Sheet",
      step: 22,
      crops: [{ name: "invite-dialog", selector: '[role="dialog"]', pad: 12 }],
    },
  },
  { kind: "web", action: { kind: "start-room" } },
  { kind: "advance", ms: 1000 },
  { kind: "bob-join" },
  { kind: "advance", ms: 1000 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "23-watch-together-lobby",
      group: "05-player-and-together",
      label: "Watch Together Lobby (2 Viewers)",
      step: 23,
    },
    label: "watch-together",
  },
  { kind: "web", action: { kind: "go-back" } },
  { kind: "advance", ms: 400 },
  { kind: "bob-host" },
  { kind: "advance", ms: 1000 },
  { kind: "web", action: { kind: "open-library", label: "Movies" } },
  { kind: "advance", ms: 300 },
  { kind: "web", action: { kind: "open-home" } },
  { kind: "advance", ms: 800 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "24-home-with-active-room",
      group: "05-player-and-together",
      label: "Home With Active Watch Together Row",
      step: 24,
    },
  },

  // 7. Settings (Dark & Light) + Mobile 390x844 (Home, Library Picker, Detail, Player)
  { kind: "web", action: { kind: "open-account-menu" } },
  { kind: "advance", ms: 250 },
  { kind: "web", action: { kind: "click-menu-item", label: "Settings" } },
  { kind: "advance", ms: 400 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "25-settings-desktop-dark",
      group: "06-settings-and-mobile",
      label: "Settings (Desktop Dark)",
      step: 25,
    },
  },
  { kind: "advance", ms: 10 },
  { kind: "web", action: { kind: "set-theme", theme: "light" } },
  { kind: "advance", ms: 10 },
  {
    kind: "web",
    action: {
      kind: "capture",
      id: "26-settings-desktop-light",
      group: "06-settings-and-mobile",
      label: "Settings (Desktop Light)",
      step: 26,
    },
  },
  { kind: "advance", ms: 10 },
  { kind: "web", action: { kind: "set-theme", theme: "dark" } },

  // 8. Mobile 390x844 (Sign-in, Home, Library Picker, Detail, Player) on dedicated mobile host
  { kind: "mobile", action: { kind: "set-theme", theme: "dark" } },
  { kind: "advance", ms: 10 },
  {
    kind: "mobile",
    action: {
      kind: "capture",
      id: "27-mobile-connect-dark",
      group: "06-settings-and-mobile",
      label: "Mobile Sign-in (390×844 Dark)",
      step: 27,
    },
  },
  { kind: "mobile", action: { kind: "connect" } },
  { kind: "advance", ms: 500 },
  { kind: "mobile", action: { kind: "approve" } },
  { kind: "advance", ms: 1500 },
  {
    kind: "mobile",
    action: {
      kind: "capture",
      id: "28-mobile-home-dark",
      group: "06-settings-and-mobile",
      label: "Mobile Home (390×844 Dark)",
      step: 28,
      crops: [{ name: "mobile-nav", selector: 'nav[aria-label="Primary"]', pad: 6 }],
    },
    label: "mobile-and-light",
  },
  { kind: "mobile", action: { kind: "open-mobile-libraries" } },
  { kind: "advance", ms: 400 },
  { kind: "mobile", action: { kind: "open-mobile-libraries" } },
  { kind: "advance", ms: 400 },
  {
    kind: "mobile",
    action: {
      kind: "capture",
      id: "29-mobile-library-picker",
      group: "06-settings-and-mobile",
      label: "Mobile Library Picker Drawer (390×844)",
      step: 29,
    },
  },
  { kind: "mobile", action: { kind: "escape" } },
  { kind: "advance", ms: 300 },
  { kind: "mobile", action: { kind: "open-detail", titlePrefix: "The Extremely Long" } },
  { kind: "advance", ms: 500 },
  {
    kind: "mobile",
    action: {
      kind: "capture",
      id: "30-mobile-detail-long",
      group: "06-settings-and-mobile",
      label: "Mobile Detail (390×844, 115-char Title)",
      step: 30,
    },
  },
  { kind: "mobile", action: { kind: "play-from-detail" } },
  { kind: "advance", ms: 800 },
  {
    kind: "mobile",
    action: {
      kind: "capture",
      id: "31-mobile-player-dark",
      group: "06-settings-and-mobile",
      label: "Mobile Player (390×844)",
      step: 31,
      crops: [
        { name: "top-bar", region: "top-left", width: 390, height: 100 },
        { name: "bottom-bar", region: "bottom-center", width: 390, height: 140 },
      ],
    },
  },
];

export default test<Act, State, typeof hosts>({
  id: "web-ui-audit",
  description:
    "Harvests every Web UI surface, stress state, theme, viewport, and fault state via Tear DST",
  maxSteps: plan.length + 4,
  hosts,
  links: { web: ["emulator"], mobile: ["emulator"], bob: ["emulator"] },
  horizonMs: 400,
  allowPending: true,
  cover: {
    auth: 100,
    "hydrating-skeleton": 100,
    "home-and-chrome": 100,
    "library-and-detail": 100,
    "player-and-fault": 100,
    "watch-together": 100,
    "mobile-and-light": 100,
  },
  state: () => ({ cursor: 0, held: false, bobJoined: false, labels: [] }),
  choices(w): Choice<Act>[] {
    const step = plan[w.state.cursor];
    if (!step) return [];
    const { web } = snapshots(w);
    switch (step.kind) {
      case "web":
        return [choice<Act>({ web: step.action }, 1)];
      case "mobile":
        return [choice<Act>({ mobile: step.action }, 1)];
      case "hold":
        return [choice<Act>(env.hold("web>emulator"), 1)];
      case "release":
        return [choice<Act>(env.release("web>emulator"), 1)];
      case "advance":
        return [choice<Act>(env.advance(step.ms), 1)];
      case "bob-join": {
        const roomId = web?.roomId;
        if (!roomId) return [choice<Act>(env.advance(500), 1)];
        return [choice<Act>({ bob: { kind: "join", room: roomId } }, 1)];
      }
      case "bob-host":
        return [choice<Act>({ bob: { kind: "join", room: null } }, 1)];
    }
  },
  act(w, a) {
    const step = plan[w.state.cursor];
    if ((step?.kind === "web" || step?.kind === "mobile") && step.label)
      w.state.labels.push(step.label);
    if ("web" in a) {
      w.hosts.web.send(a.web);
      w.state.cursor += 1;
      return;
    }
    if ("mobile" in a) {
      w.hosts.mobile.send(a.mobile);
      w.state.cursor += 1;
      return;
    }
    if ("bob" in a) {
      w.state.bobJoined = true;
      w.hosts.bob.send(a.bob);
      w.state.cursor += 1;
      return;
    }
    const change = a as { env: { kind: string; link?: string; ms?: number } };
    if (change.env.kind === "hold") {
      w.state.held = true;
      w.env.hold("web>emulator");
      w.state.cursor += 1;
      return;
    }
    if (change.env.kind === "release") {
      w.state.held = false;
      w.env.release("web>emulator");
      w.state.cursor += 1;
      return;
    }
    w.env.advance(change.env.ms ?? 500);
    if (step?.kind === "advance") w.state.cursor += 1;
  },
  check(w) {
    for (const label of w.state.labels) w.collect(label);
    const { web } = snapshots(w);
    if (!web) return;
    if (web.screen === "ready" && !w.state.held) {
      assert(
        web.alerts.every((msg) => !msg.toLowerCase().includes("typeerror")),
        "no-runtime-error-alert",
        `unexpected runtime alert: ${web.alerts.join("; ")}`,
      );
    }
  },
});
