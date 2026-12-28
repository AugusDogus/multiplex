import { appendFileSync, mkdirSync, readdirSync } from "node:fs";
import { join } from "node:path";
import { browser } from "@anomaly/tear-browser";
import type { BrowserContext, Page } from "@anomaly/tear-browser";
import { bridgeEmulator, bridgeImages, bridgeMedia, localEmulator } from "./web";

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

type AuditCropRegion = "top-left" | "top-right" | "bottom-left" | "bottom-center" | "bottom-right";

type AuditCropSpec =
  | { readonly name: string; readonly selector: string; readonly pad?: number }
  | {
      readonly name: string;
      readonly region: AuditCropRegion;
      readonly width?: number;
      readonly height?: number;
    };

export type WebAuditAction =
  | { readonly kind: "set-theme"; readonly theme: "dark" | "light" }
  | { readonly kind: "connect" }
  | { readonly kind: "approve" }
  | { readonly kind: "open-more" }
  | { readonly kind: "close-more" }
  | { readonly kind: "open-home" }
  | { readonly kind: "toggle-sidebar" }
  | { readonly kind: "open-account-menu" }
  | { readonly kind: "open-search"; readonly query: string }
  | { readonly kind: "open-poster-menu"; readonly titlePrefix: string }
  | { readonly kind: "click-menu-item"; readonly label: string }
  | { readonly kind: "open-library"; readonly label: string }
  /** The phone library title, which opens the picker. */
  | { readonly kind: "open-library-switcher" }
  | {
      readonly kind: "open-pivot";
      readonly label: "Recommended" | "Library" | "Collections" | "Playlists" | "Categories";
    }
  | { readonly kind: "open-detail"; readonly titlePrefix: string }
  | { readonly kind: "play-from-detail" }
  | { readonly kind: "open-player-settings" }
  | { readonly kind: "close-player" }
  | { readonly kind: "watch-together" }
  | { readonly kind: "start-room" }
  | { readonly kind: "open-settings" }
  | { readonly kind: "open-mobile-libraries" }
  | { readonly kind: "go-back" }
  | { readonly kind: "escape" }
  | {
      readonly kind: "capture";
      readonly id: string;
      readonly group: string;
      readonly label: string;
      readonly step: number;
      readonly crops?: readonly AuditCropSpec[];
    };

export type WebAuditSnapshot = {
  readonly screen: "connect" | "linking" | "loading" | "ready";
  readonly pathname: string;
  readonly theme: string;
  readonly viewport: { readonly width: number; readonly height: number };
  readonly hasPlayer: boolean;
  readonly hasRoom: boolean;
  readonly roomId: string | null;
  readonly hasDialog: boolean;
  readonly hasMenu: boolean;
  readonly tiles: number;
  readonly alerts: readonly string[];
};

const capturedByDir = new Map<string, Set<string>>();

function auditDir(): string | null {
  const dir = process.env["MPX_UI_AUDIT_DIR"]?.trim();
  return dir && dir.length > 0 ? dir : null;
}

async function computeClip(
  page: Page,
  crop: AuditCropSpec,
): Promise<{ x: number; y: number; width: number; height: number } | null> {
  const vp = page.viewportSize() ?? { width: 1440, height: 900 };
  if ("region" in crop) {
    const w = Math.min(crop.width ?? 420, vp.width);
    const h = Math.min(crop.height ?? 140, vp.height);
    switch (crop.region) {
      case "top-left":
        return { x: 0, y: 0, width: w, height: h };
      case "top-right":
        return { x: Math.max(0, vp.width - w), y: 0, width: w, height: h };
      case "bottom-left":
        return { x: 0, y: Math.max(0, vp.height - h), width: w, height: h };
      case "bottom-center":
        return {
          x: Math.max(0, Math.round((vp.width - w) / 2)),
          y: Math.max(0, vp.height - h),
          width: w,
          height: h,
        };
      case "bottom-right":
        return {
          x: Math.max(0, vp.width - w),
          y: Math.max(0, vp.height - h),
          width: w,
          height: h,
        };
    }
  }
  const rect = await page.evaluate((sel) => {
    const el = document.querySelector(sel);
    if (!el) return null;
    const r = el.getBoundingClientRect();
    if (r.width <= 0 || r.height <= 0) return null;
    return { x: r.x, y: r.y, width: r.width, height: r.height };
  }, crop.selector);
  if (!rect) return null;
  const pad = crop.pad ?? 12;
  const x = Math.max(0, Math.floor(rect.x - pad));
  const y = Math.max(0, Math.floor(rect.y - pad));
  const maxW = vp.width - x;
  const maxH = vp.height - y;
  const width = Math.min(maxW, Math.ceil(rect.width + pad * 2));
  const height = Math.min(maxH, Math.ceil(rect.height + pad * 2));
  return width > 0 && height > 0 ? { x, y, width, height } : null;
}

async function captureFrame(
  page: Page,
  ctx: BrowserContext,
  action: Extract<WebAuditAction, { readonly kind: "capture" }>,
) {
  const dir = auditDir();
  if (!dir || !ctx.recordDir) return;
  let seen = capturedByDir.get(ctx.recordDir);
  if (!seen) {
    seen = new Set<string>();
    capturedByDir.set(ctx.recordDir, seen);
  }
  if (seen.has(action.id)) return;
  seen.add(action.id);
  mkdirSync(dir, { recursive: true });

  await ctx.frame(`audit:${action.id}`);

  const resolvedCrops = await Promise.all(
    (action.crops ?? []).map(async (crop) => {
      const clip = await computeClip(page, crop);
      return clip
        ? { name: crop.name, x: clip.x, y: clip.y, width: clip.width, height: clip.height }
        : null;
    }),
  );
  const savedCrops = resolvedCrops.filter((entry) => entry !== null);

  const meta = await page.evaluate(() => ({
    pathname: window.location.pathname + window.location.search,
    theme: document.documentElement.dataset.mpxTheme ?? "system",
  }));
  const vp = page.viewportSize() ?? { width: 1440, height: 900 };
  const record = {
    id: action.id,
    frameLabel: `audit:${action.id}`,
    group: action.group,
    label: action.label,
    step: action.step,
    tNs: ctx.nowNs().toString(),
    seed: ctx.seed.toString(),
    recordDir: ctx.recordDir,
    viewport: vp,
    theme: meta.theme,
    pathname: meta.pathname,
    crops: savedCrops,
  };
  appendFileSync(join(dir, "manifest.jsonl"), `${JSON.stringify(record)}\n`, "utf8");
}

function createWebAuditHost(viewport: { readonly width: number; readonly height: number }) {
  return browser<void, WebAuditAction, WebAuditSnapshot>({
    dir: webDist,
    spa: true,
    url: `/?emulator=${encodeURIComponent(localEmulator)}`,
    initScript: (ctx) =>
      `${bridgeEmulator(ctx.urls["emulator"] ?? "")}\n${bridgeImages(Object.values(ctx.urls))}\n${bridgeMedia()}`,
    viewport,
    act: async (page, action, ctx) => {
      page.setDefaultTimeout(4000);
      switch (action.kind) {
        case "set-theme":
          await page.emulateMedia({ colorScheme: action.theme });
          await page.evaluate((theme) => {
            document.documentElement.dataset.mpxTheme = theme;
            document.documentElement.style.colorScheme = theme;
          }, action.theme);
          return { done: true };
        case "connect": {
          if (hlsChunk) await page.evaluate((path) => import(path).then(() => undefined), hlsChunk);
          await page.fill("form[data-emulator-form] input", localEmulator);
          await page.click("form[data-emulator-form] button[type=submit]");
          return { done: true };
        }
        case "approve":
          await page.click("text=Approve PIN");
          return { done: true };
        case "open-more":
          await page.locator('[data-slot="sidebar"] button', { hasText: /^More$/ }).click();
          return { done: true };
        case "close-more":
          await page.locator('[data-slot="sidebar"] button', { hasText: /^Back$/ }).click();
          return { done: true };
        case "open-home": {
          const sidebarHome = page.locator('[data-slot="sidebar"] a', { hasText: /^Home$/ });
          if (await sidebarHome.isVisible().catch(() => false)) {
            await sidebarHome.click();
          } else {
            const brandHome = page.locator('[data-slot="sidebar-header"] a').first();
            if (await brandHome.isVisible().catch(() => false)) {
              await brandHome.click();
            } else {
              await page.locator('nav[aria-label="Primary"] a', { hasText: /^Home$/ }).click();
            }
          }
          return { done: true };
        }
        case "toggle-sidebar":
          await page.locator('[data-slot="sidebar-trigger"]').first().click();
          return { done: true };
        case "open-account-menu":
          await page.locator('[data-slot="sidebar-footer"] button').first().click();
          return { done: true };
        case "open-search": {
          const trigger = page.locator('button[aria-label="Search or jump to"]').first();
          await trigger.click();
          const input = page.locator('input[aria-label="Search or jump to"]').last();
          await input.fill(action.query);
          return { done: true };
        }
        case "open-poster-menu":
          await page
            .locator(`button[aria-label^="Options for ${action.titlePrefix}"]`)
            .first()
            .click({ force: true });
          return { done: true };
        case "click-menu-item":
          await page.locator('[role="menuitem"]', { hasText: action.label }).first().click();
          return { done: true };
        case "open-library-switcher":
          await page.locator('button[aria-label^="Switch library"]:visible').first().click();
          return { done: true };
        case "open-library":
          await page
            .locator('[data-slot="sidebar"] a, [data-slot="sidebar"] button', {
              hasText: new RegExp(`^${action.label}$`),
            })
            .first()
            .click();
          return { done: true };
        case "open-pivot":
          await page
            .locator('[aria-label="Library views"] button, [aria-label="Library views"] a', {
              hasText: action.label,
            })
            .first()
            .click();
          return { done: true };
        case "open-detail":
          await page
            .locator(
              `.mpx-tile a[aria-label*="${action.titlePrefix}"], .mpx-tile button[aria-label*="${action.titlePrefix}"]`,
            )
            .first()
            .click({ position: { x: 16, y: 16 } });
          return { done: true };
        case "play-from-detail":
          await page
            .locator("main button", { hasText: /^(?:Play|Resume)/ })
            .first()
            .click();
          return { done: true };
        case "open-player-settings":
          await page.locator('button[aria-label="Settings"]').first().click();
          return { done: true };
        case "close-player":
          await page.locator('button[aria-label="Close"]').first().click();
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
        case "open-settings":
          await page.locator('[data-slot="sidebar-footer"] button').first().click();
          await page.locator('[role="menuitem"]', { hasText: "Settings" }).first().click();
          return { done: true };
        case "open-mobile-libraries":
          await page
            .locator('nav[aria-label="Primary"] button, nav[aria-label="Primary"] a', {
              hasText: /Librar(?:y|ies)/i,
            })
            .first()
            .click();
          return { done: true };
        case "go-back":
          await page.goBack();
          return { done: true };
        case "escape":
          await page.keyboard.press("Escape");
          return { done: true };
        case "capture":
          await captureFrame(page, ctx, action);
          return { done: true };
      }
    },
    observe: (page: Page) =>
      page.evaluate((): WebAuditSnapshot => {
        const screen = document.querySelector(".web-pin")
          ? "linking"
          : document.querySelector(".web-shell")
            ? "ready"
            : document.querySelector("[data-screen='connect']")
              ? "connect"
              : "loading";
        const room = document.querySelector(".mpx-room");
        const match = /^\/(?:room|r)\/([^/]+)/.exec(window.location.pathname);
        return {
          screen,
          pathname: window.location.pathname + window.location.search,
          theme: document.documentElement.dataset.mpxTheme ?? "system",
          viewport: { width: window.innerWidth, height: window.innerHeight },
          hasPlayer: document.querySelector('[aria-label^="Now playing:"]') !== null,
          hasRoom: room !== null,
          roomId: room && match?.[1] ? decodeURIComponent(match[1]) : null,
          hasDialog: document.querySelector("dialog[open], [role='dialog']") !== null,
          hasMenu: document.querySelector("[role='menu']") !== null,
          tiles: document.querySelectorAll(".mpx-tile").length,
          alerts: Array.from(document.querySelectorAll("[role=alert]"), (e) => e.textContent ?? ""),
        };
      }),
  });
}

export const webAuditHost = createWebAuditHost({ width: 1440, height: 900 });
export const webMobileAuditHost = createWebAuditHost({ width: 390, height: 844 });
