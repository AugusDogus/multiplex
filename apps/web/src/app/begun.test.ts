import { expect, test } from "bun:test";
import { fromPartial } from "@total-typescript/shoehorn";
import type { VerifiedServer } from "../client/discovery";
import type { MediaItem } from "../client/library";
import { Begun } from "./begun";

const server = (machineIdentifier: string) => fromPartial<VerifiedServer>({ machineIdentifier });
const item = (ratingKey: string, lastViewedAt?: number): MediaItem => ({
  ratingKey,
  key: `/library/metadata/${ratingKey}`,
  type: "movie",
  title: ratingKey,
  ...(lastViewedAt === undefined ? {} : { lastViewedAt }),
});
const haus = server("haus");
const cabin = server("cabin");
const keys = (row: readonly Begun[]) => row.map(Begun.key);

test("titles of every server stand by when they were watched, and the same number twice", () => {
  const row = Begun.byTime([
    { server: haus, items: [item("1", 300), item("2", 100)] },
    { server: cabin, items: [item("1", 200)] },
  ]);
  expect(keys(row)).toEqual(["haus/1", "cabin/1", "haus/2"]);
});

test("one server's titles stay in the order it gave them, also a next episode without a time", () => {
  const own = [item("next"), item("2", 300), item("later"), item("3", 100), item("odd", 200)];
  expect(keys(Begun.byTime([{ server: haus, items: own }]))).toEqual(
    own.map(({ ratingKey }) => `haus/${ratingKey}`),
  );
  const joined = Begun.byTime([
    { server: haus, items: own },
    { server: cabin, items: [item("1", 200)] },
  ]);
  expect(keys(joined)).toEqual([
    "haus/next",
    "haus/2",
    "haus/later",
    "cabin/1",
    "haus/3",
    "haus/odd",
  ]);
});

test("under the viewer's hand nothing moves: what is gone leaves, and what is new stands last", () => {
  const row = Begun.byTime([
    { server: haus, items: [item("2", 400), item("1", 300)] },
    { server: cabin, items: [item("1", 350)] },
  ]);
  expect(keys(Begun.inPlace(row, ["haus/1", "haus/gone", "haus/2"]))).toEqual([
    "haus/1",
    "haus/2",
    "cabin/1",
  ]);
});
