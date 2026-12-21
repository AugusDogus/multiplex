import { browser } from "@anomaly/tear-browser";
import type { Page } from "@anomaly/tear-browser";

/** What a viewer does in the real built `@multiplex/web` page. Acts click and type, never await. */
export type WebAction =
  | { readonly kind: "connect" }
  | { readonly kind: "approve" }
  | { readonly kind: "open-rooms" }
  | { readonly kind: "close-sheet" }
  /** Hero "Watch Together", then "Start room" in the invite sheet. */
  | { readonly kind: "watch-together" }
  | { readonly kind: "start-room" }
  | { readonly kind: "toggle-ready" }
  | { readonly kind: "chat"; readonly body: string };

/** The page as a viewer sees it, read from the DOM. */
export type WebSnapshot = {
  readonly screen: "connect" | "linking" | "loading" | "ready";
  readonly pin: string | null;
  readonly status: readonly string[];
  readonly alerts: readonly string[];
  readonly server: string | null;
  readonly sheet: string | null;
  readonly tiles: number;
  /** The Watch Together room on screen: its id, phase, seats and chat log. */
  readonly room: {
    readonly id: string;
    readonly phase: string;
    readonly seats: readonly string[];
    readonly ready: boolean;
    readonly chat: readonly string[];
  } | null;
};

/**
 * tear bridges a page's `fetch`, XHR, EventSource and WebSockets, but not the browser's own image
 * loads, so a poster from the emulator would escape. Load `<img>` sources on a peer through
 * `fetch` (and so the switch) instead, shown from a `blob:` URL; every other image is untouched.
 */
function bridgeImages(peers: readonly string[]) {
  return `(() => {
    const peers = ${JSON.stringify(peers)};
    const src = Object.getOwnPropertyDescriptor(HTMLImageElement.prototype, "src");
    const setAttribute = Element.prototype.setAttribute;
    const bridged = (img, url) => {
      if (!peers.some((origin) => String(url).startsWith(origin))) return false;
      fetch(String(url))
        .then((response) => response.blob())
        .then((blob) => src.set.call(img, URL.createObjectURL(blob)))
        .catch(() => {});
      return true;
    };
    Object.defineProperty(HTMLImageElement.prototype, "src", {
      configurable: true,
      get: src.get,
      set(url) { if (!bridged(this, url)) src.set.call(this, url); },
    });
    Element.prototype.setAttribute = function (name, value) {
      if (this instanceof HTMLImageElement && String(name).toLowerCase() === "src" && bridged(this, value)) return;
      return setAttribute.call(this, name, value);
    };
  })();`;
}

/**
 * The production build of `apps/web` (`bun --filter @multiplex/web build`), served as a single-page
 * app in headless Chromium. Its `fetch` and WebSockets to the emulator travel through tear's
 * switch; its clock, timers and randomness are tear's.
 */
export const webHost = browser<void, WebAction, WebSnapshot>({
  dir: new URL("../../../../apps/web/dist/", import.meta.url),
  spa: true,
  initScript: (ctx) => bridgeImages(Object.values(ctx.urls)),
  viewport: { width: 1024, height: 720 },
  act: async (page, action, ctx) => {
    switch (action.kind) {
      case "connect": {
        const origin = ctx.urls["emulator"] ?? "";
        await page.fill("form.web-card input", origin);
        await page.click("form.web-card button[type=submit]");
        return { done: true };
      }
      case "approve":
        await page.click("text=Approve PIN");
        return { done: true };
      case "open-rooms":
        await page.click("header >> text=Rooms");
        return { done: true };
      case "close-sheet":
        await page.keyboard.press("Escape");
        return { done: true };
      case "watch-together":
        await page.click(".mpx-hero >> text=Watch Together");
        return { done: true };
      case "start-room":
        await page.click("text=Start room");
        return { done: true };
      case "toggle-ready":
        await page.click(".mpx-room__actions button[aria-pressed]");
        return { done: true };
      case "chat": {
        // A long log scrolls the composer; forced input and a form submit need no scrolling,
        // which would wait on animation frames tear holds while an act runs.
        const composer = page.locator("form.mpx-chat__composer");
        await composer.locator("input").fill(action.body, { force: true });
        await composer.evaluate((form) => {
          if (form instanceof HTMLFormElement) form.requestSubmit();
        });
        return { done: true };
      }
    }
  },
  observe: (page: Page) =>
    page.evaluate((): WebSnapshot => {
      const screen = document.querySelector(".web-pin")
        ? "linking"
        : document.querySelector(".web-shell")
          ? "ready"
          : document.querySelector("form.web-card")
            ? "connect"
            : "loading";
      return {
        screen,
        pin: document.querySelector(".web-pin")?.textContent ?? null,
        status: Array.from(document.querySelectorAll("[role=status]"), (e) => e.textContent ?? ""),
        alerts: Array.from(document.querySelectorAll("[role=alert]"), (e) => e.textContent ?? ""),
        server:
          document.querySelector(".web-header .web-muted, .web-header select")?.textContent ?? null,
        sheet: document.querySelector("dialog[open] h2, [role=dialog] h2")?.textContent ?? null,
        tiles: document.querySelectorAll(".mpx-tile").length,
        room: (() => {
          const room = document.querySelector(".mpx-room");
          if (!room) return null;
          const overline = room.querySelector(".mpx-room__overline")?.textContent ?? "";
          return {
            id: overline.replace(/^Room /, ""),
            phase: room.getAttribute("data-phase") ?? "",
            seats: Array.from(room.querySelectorAll(".mpx-seat__name"), (e) => e.textContent ?? ""),
            ready: room.querySelector(".mpx-room__actions button[aria-pressed=true]") !== null,
            chat: Array.from(room.querySelectorAll(".mpx-chat__body"), (e) => e.textContent ?? ""),
          };
        })(),
      };
    }),
});
