import { expect, test } from "bun:test";
import { ThemePreferences } from "./theme-preferences";

test("a choice saved under a palette's old name still works", () => {
  const saved = ThemePreferences.parse(
    JSON.stringify({
      version: 1,
      themes: [],
      light: "builtin:t3-chat:light",
      dark: "builtin:t3-chat:dark",
    }),
  );
  if (!saved.ok) throw new Error(saved.error);
  expect(ThemePreferences.resolve(saved.value, "light")?.name).toBe("Berry");
  expect(ThemePreferences.resolve(saved.value, "dark")?.name).toBe("Berry");
});
