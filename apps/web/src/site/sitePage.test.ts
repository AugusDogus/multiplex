import { describe, expect, test } from "bun:test";
import { SitePage } from "./sitePage";

const at = (path: string) => SitePage.of(`https://multiplex.gg${path}`);

describe("SitePage.of", () => {
  test("the pages about Multiplex open without the app", () => {
    expect(at("/about")).toBe("About");
    expect(at("/about/")).toBe("About");
    expect(at("/privacy?from=home#stored")).toBe("Privacy");
  });

  test("every address of the app is the app's", () => {
    for (const path of ["/", "/library?section=1", "/item/42", "/r/abc", "/settings", "/rooms"])
      expect(at(path)).toBe("App");
  });

  test("an address nothing lives at is not found", () => {
    for (const path of ["/download", "/about/team", "/item/a%2Fb", "/hub?key=nope"])
      expect(at(path)).toBe("NotFound");
  });
});
