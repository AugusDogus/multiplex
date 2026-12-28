import { expect, test } from "bun:test";
import { EmulatorSwitch } from "./emulatorSwitch";

test("only an address on this computer is an emulator", () => {
  expect(EmulatorSwitch.local("http://127.0.0.1:32401/")).toBe("http://127.0.0.1:32401");
  expect(EmulatorSwitch.local("http://localhost:4000")).toBe("http://localhost:4000");
  expect(EmulatorSwitch.local("http://[::1]:4000")).toBe("http://[::1]:4000");
  for (const address of [
    "https://evil.example",
    "http://127.0.0.1@evil.example",
    "http://127.0.0.1.evil.example",
    "http://localhost.evil.example",
    "http://192.168.1.2:32401",
    "javascript:alert(1)",
    "",
  ])
    expect(EmulatorSwitch.local(address)).toBeUndefined();
});

test("a link cannot choose another address, and a production build offers none", () => {
  const link = "?emulator=https%3A%2F%2Fevil.example";
  expect(EmulatorSwitch.offered(link, true)).toBe(EmulatorSwitch.defaultOrigin);
  expect(EmulatorSwitch.offered(link, false)).toBeUndefined();
  expect(EmulatorSwitch.offered("?emulator=", true)).toBe(EmulatorSwitch.defaultOrigin);
  expect(EmulatorSwitch.offered("", true)).toBeUndefined();
  // As the tests run, without the flag.
  expect(EmulatorSwitch.available).toBe(false);
});
