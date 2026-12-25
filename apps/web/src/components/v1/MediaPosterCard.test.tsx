import { afterEach, expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { MediaPosterCard } from "./MediaPosterCard";

const original = Object.getOwnPropertyDescriptor(globalThis, "IntersectionObserver");
afterEach(() => {
  if (original) Object.defineProperty(globalThis, "IntersectionObserver", original);
  else Reflect.deleteProperty(globalThis, "IntersectionObserver");
});

const card = () =>
  renderToStaticMarkup(
    <MediaPosterCard
      title="First Light"
      subtitle="2024"
      thumb="https://images.example/first-light.jpg"
      href="/item/101"
      watched
      onOpen={() => {}}
      onPlay={() => {}}
      onMarkUnwatched={() => {}}
    />,
  );

test("a card not yet near the viewport is a titled link without artwork or controls", () => {
  Object.defineProperty(globalThis, "IntersectionObserver", {
    configurable: true,
    value: Object,
  });
  const html = card();
  expect(html).toContain('href="/item/101"');
  expect(html).toContain("First Light");
  expect(html).toContain("Watched");
  expect(html).not.toContain("first-light.jpg");
  expect(html).not.toContain("<button");
});

test("a card is complete where nothing can say what is near", () => {
  Reflect.deleteProperty(globalThis, "IntersectionObserver");
  const html = card();
  expect(html).toContain("first-light.jpg");
  expect(html).toContain('aria-label="Options for First Light"');
  expect(html).toContain('aria-label="Play First Light"');
});
