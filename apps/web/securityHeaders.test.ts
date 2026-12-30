import { expect, test } from "bun:test";
import { emulatorMark, securityHeaders } from "./securityHeaders";

function directives(page: string) {
  const { "content-security-policy": policy } = securityHeaders(page);
  return new Map(
    policy.split("; ").map((directive): [string, readonly string[]] => {
      const [name = "", ...sources] = directive.split(" ");
      return [name, sources];
    }),
  );
}

test("only the build's own scripts run, and its inline one by hash", () => {
  const page = `<script>alert(1)</script><script type="module" src="/assets/a.js"></script>`;
  expect(directives(page).get("script-src")).toEqual([
    "'self'",
    "'sha256-bhHHL3z2vDgxUt0W3dWQOrprscmda2Y5pLsLg4GF+pI='",
  ]);
});

test("the page cannot be framed, and nothing is allowed that is not named", () => {
  const policy = directives("");
  expect(policy.get("default-src")).toEqual(["'none'"]);
  expect(policy.get("frame-ancestors")).toEqual(["'none'"]);
  expect([...policy.values()].flat()).not.toContain("'unsafe-inline'");
});

test("only a build for the emulator may use plain HTTP and WebSockets", () => {
  const plain = ["http:", "ws:"];
  expect(directives("").get("connect-src")).not.toContain(plain[0]);
  expect(directives(`${emulatorMark} />`).get("connect-src")).toEqual(
    expect.arrayContaining(plain),
  );
});

test("the front door may play its own clip", () => {
  expect(directives("").get("media-src")).toContain("'self'");
});
