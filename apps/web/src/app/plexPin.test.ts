import { afterEach, beforeEach, expect, spyOn, test } from "bun:test";
import { PlexSignIn } from "./plexPin";

const inMinutes = (minutes: number) => new Date(Date.now() + minutes * 60_000).toISOString();
const original = Object.getOwnPropertyDescriptor(globalThis, "window");
const here = "https://multiplex.gg/r/abc";
let left: string[];
let kept: Map<string, string>;
let keeps: boolean;
let asked: Request[];
let answer: () => Response;
let calls: { mockRestore: () => void };

beforeEach(() => {
  left = [];
  kept = new Map();
  keeps = true;
  asked = [];
  answer = () => Response.json({ id: 7, code: "strong", expiresAt: inMinutes(30) });
  Object.defineProperty(globalThis, "window", {
    configurable: true,
    value: { location: { href: here, assign: (url: string) => void left.push(url) } },
  });
  Object.defineProperty(globalThis, "sessionStorage", {
    configurable: true,
    value: {
      setItem: (key: string, value: string) => {
        if (!keeps) throw new Error("blocked");
        kept.set(key, value);
      },
    },
  });
  calls = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(
      async (input: string | URL | Request, init?: RequestInit) => {
        asked.push(new Request(input, init));
        return answer();
      },
      { preconnect: () => {} },
    ),
  );
  PlexSignIn.drop();
});
afterEach(() => {
  calls.mockRestore();
  if (original) Object.defineProperty(globalThis, "window", original);
  else Reflect.deleteProperty(globalThis, "window");
  Reflect.deleteProperty(globalThis, "sessionStorage");
});

test("the PIN asked for ahead takes the viewer to Plex and back to the same address", async () => {
  PlexSignIn.prefetch();
  PlexSignIn.prefetch();
  expect(await PlexSignIn.go()).toBeUndefined();
  expect(asked).toHaveLength(1);
  expect(asked[0]?.url).toBe("https://clients.plex.tv/api/v2/pins?strong=true");

  expect(left).toHaveLength(1);
  const [address = "", params = ""] = left[0]?.split("#?") ?? [];
  expect(address).toBe("https://app.plex.tv/auth");
  expect(Object.fromEntries(new URLSearchParams(params))).toMatchObject({
    code: "strong",
    clientID: asked[0]?.headers.get("X-Plex-Client-Identifier"),
    forwardUrl: here,
  });
  expect(kept.get("mpx.pendingAuth")).toBe(JSON.stringify({ id: 7, code: "strong" }));
});

test("a PIN that failed or ran out before the click is asked for again", async () => {
  for (const early of [
    () => Response.json({ id: 6, code: "old", expiresAt: inMinutes(0.2) }),
    () => new Response("no", { status: 503 }),
  ]) {
    const good = answer;
    answer = early;
    PlexSignIn.prefetch();
    await Bun.sleep(1);
    answer = good;
    expect(await PlexSignIn.go()).toBeUndefined();
    expect(left.at(-1)).toContain("code=strong");
  }
});

test("nobody is sent away when it cannot work, and the reason is named", async () => {
  answer = () => new Response("slow down", { status: 429 });
  expect((await PlexSignIn.go())?.text).toContain("too many requests");
  answer = () => {
    throw new TypeError("Failed to fetch");
  };
  expect((await PlexSignIn.go())?.text).toContain("did not answer");
  answer = () => Response.json({ id: 7, code: "strong" });
  keeps = false;
  expect((await PlexSignIn.go())?.text).toContain("Allow site data");
  expect(left).toEqual([]);
});
