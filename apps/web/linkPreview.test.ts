import { expect, test } from "bun:test";
import { LinkPreview } from "./linkPreview";

const of = (path: string) => LinkPreview.of(`https://multiplex.gg${path}`);
const page = (preview: LinkPreview) =>
  LinkPreview.into("<head><!-- link preview --></head>", preview);

test("a shared title or room gets words of its own, and other pages the site's", () => {
  expect(of("/")).toBe("front");
  expect(of("/item/102?server=abc")).toBe("title");
  expect(of("/watch/102")).toBe("title");
  expect(of("/r/film-night")).toBe("room");
  expect(of("/?roomId=film-night")).toBe("room");
  for (const path of ["/about", "/privacy", "/settings", "/nope"]) expect(of(path)).toBe("other");
});

test("every page has the picture, with its size and what is on it", () => {
  for (const preview of LinkPreview.all) {
    const html = page(preview);
    expect(html).toContain('property="og:image" content="https://multiplex.gg/link-preview.jpg"');
    expect(html).toContain('property="og:image:width" content="1200"');
    expect(html).toContain('property="og:image:alt" content="A better app for Plex');
    expect(html).toContain('name="twitter:card" content="summary_large_image"');
  }
});

test("only the front door names an address, so a shared link stays the link", () => {
  expect(page("front")).toContain('property="og:url" content="https://multiplex.gg/"');
  for (const preview of ["title", "room", "other"] as const)
    expect(page(preview)).not.toContain("og:url");
});

test("a pull request's build names its own address, and every other build the real site", () => {
  const domain = "web-multiplex-pr-7.up.railway.app";
  const site = LinkPreview.site({
    RAILWAY_ENVIRONMENT_NAME: "multiplex-pr-7",
    RAILWAY_PUBLIC_DOMAIN: domain,
  });
  const html = LinkPreview.into("<!-- link preview -->", "front", site);
  expect(html).toContain(`property="og:image" content="https://${domain}/link-preview.jpg"`);
  expect(html).toContain(`property="og:url" content="https://${domain}/"`);
  for (const env of [
    {},
    { RAILWAY_ENVIRONMENT_NAME: "production", RAILWAY_PUBLIC_DOMAIN: domain },
    { RAILWAY_ENVIRONMENT_NAME: "multiplex-pr-7" },
  ])
    expect(LinkPreview.site(env)).toBe("https://multiplex.gg");
});
