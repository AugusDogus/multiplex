import { expect, test } from "bun:test";
import { Subtitles } from "../../client/subtitles";
import { Captions } from "./captions";

const plain = {
  line: "auto",
  position: "auto",
  align: "center",
  size: 100,
  vertical: "",
  region: null,
} as const;

test("lines at the bottom are drawn above the controls, and one with a place of its own is not", () => {
  const top = { ...plain, line: 0 };
  const beside = { ...plain, vertical: "rl" } as const;
  expect(Captions.drawn([plain, top, beside, plain])).toEqual([plain, plain]);
  expect(Captions.drawn([top])).toEqual([]);
});

test("the browser gets a whole file that moves lines at the bottom to a side", () => {
  expect(Captions.drawn([plain, { ...plain, align: "start" }])).toEqual([]);
  expect(Captions.drawn([plain, { ...plain, position: 10 }])).toEqual([]);
  // A line at the top may be anywhere there.
  expect(Captions.drawn([plain, { ...plain, line: 0, align: "start" }])).toEqual([plain]);
});

test("a file with styles is told apart from one that only says the word", () => {
  expect(Subtitles.isStyled("WEBVTT\n\nSTYLE\n::cue { color: lime }\n")).toBe(true);
  expect(Subtitles.isStyled("WEBVTT\n\n00:01.000 --> 00:02.000\nSTYLE is all\n")).toBe(false);
});
