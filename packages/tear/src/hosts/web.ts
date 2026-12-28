import { readdirSync } from "node:fs";
import { browser } from "@anomaly/tear-browser";
import type { Page } from "@anomaly/tear-browser";

const webDist = new URL("../../../../apps/web/dist/", import.meta.url);
const hlsChunk = (() => {
  try {
    const file = readdirSync(new URL("assets/", webDist)).find(
      (name) => name.startsWith("hls-") && name.endsWith(".js"),
    );
    return file ? `/assets/${file}` : null;
  } catch {
    return null;
  }
})();

/** What a viewer does in the real built `@multiplex/web` page. Acts click and type, never await. */
export type WebAction =
  | { readonly kind: "connect" }
  | { readonly kind: "approve" }
  | { readonly kind: "close-sheet" }
  /** Hero "Watch Together", then "Create room" in the invite sheet. */
  | { readonly kind: "watch-together" }
  | { readonly kind: "start-room" };

/** The page as a viewer sees it, read from the DOM. */
export type WebSnapshot = {
  readonly screen: "connect" | "linking" | "loading" | "ready";
  readonly pin: string | null;
  readonly status: readonly string[];
  readonly alerts: readonly string[];
  readonly server: string | null;
  readonly sheet: string | null;
  readonly tiles: number;
  /** The Watch Together room on screen: its id, phase, seats (by username) and own readiness. */
  readonly room: {
    readonly id: string;
    readonly phase: string;
    readonly seats: readonly { readonly username: string; readonly ready: boolean }[];
    readonly ready: boolean;
  } | null;
};

/**
 * tear bridges a page's `fetch`, XHR, EventSource and WebSockets, but not the browser's own image
 * loads, so a poster from the emulator would escape. Load `<img>` sources on a peer through
 * `fetch` (and so the switch) instead, shown from a `blob:` URL; every other image is untouched.
 */
export function bridgeImages(peers: readonly string[]) {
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
 * The address viewers of the tests type. The app takes no emulator but one on this computer. It has
 * no port because the emulator's own name on tear's network has none.
 */
export const localEmulator = "http://127.0.0.1";

/**
 * Sends what the page asks of `localEmulator` to the emulator's own name on tear's network. Rooms
 * say which host to join them on, so the answers name `localEmulator` again.
 */
export function bridgeEmulator(origin: string) {
  return `(() => {
    const local = new URL(${JSON.stringify(localEmulator)}).hostname;
    const peer = new URL(${JSON.stringify(origin)}).hostname;
    const bridged = (url) => {
      const to = new URL(url, location.href);
      if (to.hostname === local) to.hostname = peer;
      return to.href;
    };
    const roomHost = (host) => JSON.stringify("syncplayHost") + ":" + JSON.stringify(host);
    const tearFetch = globalThis.fetch;
    globalThis.fetch = async (input, init) => {
      const url = String(input instanceof Request ? input.url : input);
      const response = await tearFetch(input instanceof Request ? input : bridged(url), init);
      if (!new URL(url, location.href).pathname.startsWith("/rooms")) return response;
      const body = (await response.text()).replaceAll(roomHost(peer), roomHost(local));
      const { status, statusText, headers } = response;
      return new Response(status === 204 ? null : body, { status, statusText, headers });
    };
    globalThis.WebSocket = new Proxy(globalThis.WebSocket, {
      construct: (target, [url, ...rest]) => Reflect.construct(target, [bridged(String(url)), ...rest]),
    });
  })();`;
}

/**
 * tear bridges `fetch`, XHR, WebSockets, timers and Workers, but Chromium's native `MediaSource`
 * and `<video>` media pipeline run on an unvirtualized C++ thread that fires `sourceopen`,
 * `updateend` and `<video>` buffer events asynchronously during `observe()`. Bridge `MediaSource`
 * onto tear's virtual timer queue so `hls.js` still fetches and demuxes real HLS segments from the
 * emulator while `<video>` readiness advances deterministically.
 */
export function bridgeMedia() {
  return `(() => {
    const nativeCreateObjectURL = URL.createObjectURL.bind(URL);
    const nativeRevokeObjectURL = URL.revokeObjectURL.bind(URL);
    const mediaSources = new Map();
    let seq = 0;

    function timeRanges(ranges) {
      return {
        get length() { return ranges.length; },
        start(i) { return ranges[i][0]; },
        end(i) { return ranges[i][1]; },
      };
    }

    class DetSourceBuffer extends EventTarget {
      constructor(ms, mime) {
        super();
        this._ms = ms;
        this._mime = mime;
        this._ranges = [];
        this._bufEnd = 0;
        this.updating = false;
        this.mode = "segments";
        this.timestampOffset = 0;
        this.appendWindowStart = 0;
        this.appendWindowEnd = Infinity;
      }
      get buffered() { return timeRanges(this._ranges); }
      appendBuffer(data) {
        this.updating = true;
        const bytes = data && typeof data.byteLength === "number" ? data.byteLength : 0;
        setTimeout(() => {
          this.updating = false;
          // Each appended fMP4 media chunk (beyond tiny init segments) represents ~2s of segment data.
          if (bytes > 2048) {
            this._bufEnd = Math.min(this._ms._duration || 120, this._bufEnd + 2);
            this._ranges = [[0, this._bufEnd]];
            this._ms._syncMedia();
          }
          this.dispatchEvent(new Event("update"));
          this.dispatchEvent(new Event("updateend"));
        }, 0);
      }
      remove(start, end) {
        this.updating = true;
        setTimeout(() => {
          this.updating = false;
          this._ranges = this._ranges.filter(([s, e]) => e <= start || s >= end);
          this.dispatchEvent(new Event("update"));
          this.dispatchEvent(new Event("updateend"));
        }, 0);
      }
      abort() { this.updating = false; }
      changeType(mime) { this._mime = mime; }
    }

    class DetMediaSource extends EventTarget {
      static isTypeSupported(mime) {
        return typeof mime === "string" && (mime.includes("mp4") || mime.includes("avc1") || mime.includes("mp4a"));
      }
      constructor() {
        super();
        this.readyState = "closed";
        this.sourceBuffers = [];
        this.activeSourceBuffers = this.sourceBuffers;
        this._duration = NaN;
        this._media = null;
        this._metadataFired = false;
        this._canPlayFired = false;
      }
      get duration() { return this._duration; }
      set duration(v) {
        this._duration = Number(v);
        if (this._media) {
          this._media._tearState.duration = this._duration;
          this._media.dispatchEvent(new Event("durationchange"));
        }
      }
      addSourceBuffer(mime) {
        const sb = new DetSourceBuffer(this, mime);
        this.sourceBuffers.push(sb);
        return sb;
      }
      removeSourceBuffer(sb) {
        const idx = this.sourceBuffers.indexOf(sb);
        if (idx >= 0) this.sourceBuffers.splice(idx, 1);
      }
      endOfStream() {
        this.readyState = "ended";
        this.dispatchEvent(new Event("sourceended"));
      }
      _attach(media) {
        this._media = media;
        media._tearState = {
          readyState: 0,
          currentTime: 0,
          duration: Number.isFinite(this._duration) ? this._duration : 120,
          buffered: [],
          paused: true,
        };
        setTimeout(() => {
          if (this._media !== media) return;
          this.readyState = "open";
          this.dispatchEvent(new Event("sourceopen"));
        }, 0);
      }
      _syncMedia() {
        const media = this._media;
        if (!media || !media._tearState) return;
        let maxEnd = 0;
        for (const sb of this.sourceBuffers) {
          if (sb._bufEnd > maxEnd) maxEnd = sb._bufEnd;
        }
        const st = media._tearState;
        st.buffered = maxEnd > 0 ? [[0, maxEnd]] : [];
        if (Number.isFinite(this._duration) && this._duration > 0) st.duration = this._duration;
        if (!this._metadataFired && maxEnd > 0) {
          this._metadataFired = true;
          st.readyState = 1;
          media.dispatchEvent(new Event("loadedmetadata"));
        }
        if (maxEnd > 0) {
          st.readyState = maxEnd >= 10 ? 4 : 3;
          media.dispatchEvent(new Event("progress"));
          if (!this._canPlayFired) {
            this._canPlayFired = true;
            media.dispatchEvent(new Event("canplay"));
          }
          if (maxEnd >= 10) media.dispatchEvent(new Event("canplaythrough"));
        }
      }
    }

    URL.createObjectURL = function (obj) {
      if (obj instanceof DetMediaSource) {
        const url = "blob:tear-mse/" + (++seq);
        mediaSources.set(url, obj);
        return url;
      }
      return nativeCreateObjectURL(obj);
    };
    URL.revokeObjectURL = function (url) {
      if (mediaSources.has(url)) {
        mediaSources.delete(url);
        return;
      }
      return nativeRevokeObjectURL(url);
    };

    const mediaSrc = Object.getOwnPropertyDescriptor(HTMLMediaElement.prototype, "src");
    const mediaReadyState = Object.getOwnPropertyDescriptor(HTMLMediaElement.prototype, "readyState");
    const mediaCurrentTime = Object.getOwnPropertyDescriptor(HTMLMediaElement.prototype, "currentTime");
    const mediaDuration = Object.getOwnPropertyDescriptor(HTMLMediaElement.prototype, "duration");
    const mediaBuffered = Object.getOwnPropertyDescriptor(HTMLMediaElement.prototype, "buffered");
    const mediaPaused = Object.getOwnPropertyDescriptor(HTMLMediaElement.prototype, "paused");
    const nativeLoad = HTMLMediaElement.prototype.load;
    const nativePlay = HTMLMediaElement.prototype.play;
    const nativePause = HTMLMediaElement.prototype.pause;
    const nativeRemoveAttribute = Element.prototype.removeAttribute;

    Object.defineProperty(HTMLMediaElement.prototype, "src", {
      configurable: true,
      get() { return this._tearSrc ?? mediaSrc.get.call(this); },
      set(url) {
        const ms = mediaSources.get(String(url));
        if (ms) {
          this._tearSrc = String(url);
          ms._attach(this);
          return;
        }
        this._tearSrc = undefined;
        this._tearState = undefined;
        mediaSrc.set.call(this, url);
      },
    });
    Element.prototype.removeAttribute = function (name) {
      if (this instanceof HTMLMediaElement && String(name).toLowerCase() === "src" && this._tearSrc) {
        this._tearSrc = undefined;
        this._tearState = undefined;
        return;
      }
      return nativeRemoveAttribute.call(this, name);
    };
    Object.defineProperty(HTMLMediaElement.prototype, "readyState", {
      configurable: true,
      get() { return this._tearState ? this._tearState.readyState : mediaReadyState.get.call(this); },
    });
    Object.defineProperty(HTMLMediaElement.prototype, "currentTime", {
      configurable: true,
      get() { return this._tearState ? this._tearState.currentTime : mediaCurrentTime.get.call(this); },
      set(v) {
        if (this._tearState) { this._tearState.currentTime = Number(v); return; }
        mediaCurrentTime.set.call(this, v);
      },
    });
    Object.defineProperty(HTMLMediaElement.prototype, "duration", {
      configurable: true,
      get() { return this._tearState ? this._tearState.duration : mediaDuration.get.call(this); },
    });
    Object.defineProperty(HTMLMediaElement.prototype, "buffered", {
      configurable: true,
      get() { return this._tearState ? timeRanges(this._tearState.buffered) : mediaBuffered.get.call(this); },
    });
    Object.defineProperty(HTMLMediaElement.prototype, "paused", {
      configurable: true,
      get() { return this._tearState ? this._tearState.paused : mediaPaused.get.call(this); },
    });
    HTMLMediaElement.prototype.load = function () {
      if (this._tearSrc) return;
      return nativeLoad.call(this);
    };
    HTMLMediaElement.prototype.play = function () {
      if (this._tearState) {
        this._tearState.paused = false;
        this.dispatchEvent(new Event("play"));
        this.dispatchEvent(new Event("playing"));
        return Promise.resolve();
      }
      return nativePlay.call(this);
    };
    HTMLMediaElement.prototype.pause = function () {
      if (this._tearState) {
        this._tearState.paused = true;
        this.dispatchEvent(new Event("pause"));
        return;
      }
      return nativePause.call(this);
    };
    globalThis.MediaSource = DetMediaSource;
    // Let hls.js run its transmuxer on the main thread rather than booting a blob Worker iframe
    // whose async script load can finish while observe() is frozen.
    Object.defineProperty(globalThis, "Worker", { configurable: true, value: undefined });
  })();`;
}

/**
 * The production build of `apps/web`, made with `VITE_MPX_EMULATOR=1` and served as a single-page
 * app in headless Chromium. Its `fetch` and WebSockets to the emulator travel through tear's
 * switch; its clock, timers and randomness are tear's.
 */
export const webHost = browser<void, WebAction, WebSnapshot>({
  dir: webDist,
  spa: true,
  url: `/?emulator=${encodeURIComponent(localEmulator)}`,
  initScript: (ctx) =>
    `${bridgeEmulator(ctx.urls["emulator"] ?? "")}\n${bridgeImages(Object.values(ctx.urls))}\n${bridgeMedia()}`,
  viewport: { width: 1024, height: 720 },
  act: async (page, action) => {
    switch (action.kind) {
      case "connect": {
        // Pre-warm the lazy hls.js chunk in V8's module cache so `start-room` never races
        // off-thread ES module compilation against tear's `observe()` quiet check.
        if (hlsChunk) await page.evaluate((path) => import(path).then(() => undefined), hlsChunk);
        await page.fill("form[data-emulator-form] input", localEmulator);
        await page.click("form[data-emulator-form] button[type=submit]");
        return { done: true };
      }
      case "approve":
        await page.click("text=Approve PIN");
        return { done: true };
      case "close-sheet":
        await page.keyboard.press("Escape");
        return { done: true };
      case "watch-together":
        await page
          .locator(".mpx-tile button[aria-label^='Watch Together ']")
          .first()
          .click({ force: true });
        return { done: true };
      case "start-room":
        await page.click("text=Create room");
        return { done: true };
    }
  },
  observe: (page: Page) =>
    page.evaluate((): WebSnapshot => {
      const screen = document.querySelector(".web-pin")
        ? "linking"
        : document.querySelector(".web-shell")
          ? "ready"
          : document.querySelector("[data-screen='connect']")
            ? "connect"
            : "loading";
      return {
        screen,
        pin: document.querySelector(".web-pin")?.textContent ?? null,
        status: Array.from(document.querySelectorAll("[role=status]"), (e) => e.textContent ?? ""),
        alerts: Array.from(document.querySelectorAll("[role=alert]"), (e) => e.textContent ?? ""),
        server: document.querySelector(".web-account__server")?.textContent ?? null,
        sheet: document.querySelector("dialog[open] h2, [role=dialog] h2")?.textContent ?? null,
        tiles: document.querySelectorAll(".mpx-tile").length,
        room: (() => {
          const room = document.querySelector(".mpx-room");
          if (!room) return null;
          const match = /^\/(?:room|r)\/([^/]+)/.exec(window.location.pathname);
          const id = match?.[1] ? decodeURIComponent(match[1]) : "";
          // Only people connected to the room have a seat; the rest are invited.
          const seats = Array.from(room.querySelectorAll(".mpx-seat[data-seat]"), (seat) => ({
            username: seat.getAttribute("data-seat") ?? "",
            isYou: seat.querySelector(".mpx-seat__name")?.textContent?.endsWith(" (You)") === true,
            ready: seat.getAttribute("data-ready") === "true",
          }));
          return {
            id,
            phase: room.getAttribute("data-phase") ?? "",
            seats: seats.map(({ username, ready }) => ({ username, ready })),
            ready: seats.some((s) => s.isYou && s.ready),
          };
        })(),
      };
    }),
});
