import { Result } from "effect";

/** Attributes of one XML element, entity-decoded. */
export type XmlAttributes = Readonly<Record<string, string>>;

const named: Readonly<Record<string, string>> = {
  amp: "&",
  lt: "<",
  gt: ">",
  quot: '"',
  apos: "'",
};

/** `&amp;`, `&#39;` and `&#x27;` style references; anything unknown is kept verbatim. */
function decodeEntities(value: string) {
  let out = "";
  let at = 0;
  for (;;) {
    const amp = value.indexOf("&", at);
    if (amp < 0) return out + value.slice(at);
    const semi = value.indexOf(";", amp);
    out += value.slice(at, amp);
    if (semi < 0) return out + value.slice(amp);
    const name = value.slice(amp + 1, semi);
    const code = name.startsWith("#x")
      ? Number.parseInt(name.slice(2), 16)
      : name.startsWith("#")
        ? Number.parseInt(name.slice(1), 10)
        : undefined;
    const decoded =
      code !== undefined && Number.isInteger(code) && code >= 0 && code <= 0x10ffff
        ? String.fromCodePoint(code)
        : named[name];
    out += decoded ?? value.slice(amp, semi + 1);
    at = semi + 1;
  }
}

const isSpace = (ch: string | undefined) => ch === " " || ch === "\n" || ch === "\t" || ch === "\r";
const isNameEnd = (ch: string | undefined) =>
  ch === undefined || isSpace(ch) || ch === "/" || ch === ">" || ch === "=";

/**
 * A small, strict scanner for the flat attribute-only XML plex.tv still serves (for example
 * `<MediaContainer><User id="1" title="Ann" /></MediaContainer>`). It walks tags character by
 * character, skips declarations, comments and CDATA, and returns the attributes of every element
 * named `element` at any depth. Malformed markup is a failure, never a partial guess.
 */
export const Xml = {
  elements: (text: string, element: string): Result.Result<readonly XmlAttributes[], string> => {
    const found: XmlAttributes[] = [];
    let i = 0;
    const skipTo = (marker: string, what: string): string | undefined => {
      const end = text.indexOf(marker, i);
      if (end < 0) return `unterminated ${what} at offset ${i}`;
      i = end + marker.length;
      return undefined;
    };
    while (i < text.length) {
      const open = text.indexOf("<", i);
      if (open < 0) break;
      i = open + 1;
      let problem: string | undefined;
      if (text.startsWith("!--", i)) problem = skipTo("-->", "comment");
      else if (text.startsWith("![CDATA[", i)) problem = skipTo("]]>", "CDATA section");
      else if (text[i] === "?" || text[i] === "!" || text[i] === "/")
        problem = skipTo(">", "declaration or closing tag");
      if (problem !== undefined) return Result.fail(problem);
      if (text[open + 1] === "?" || text[open + 1] === "!" || text[open + 1] === "/") continue;

      const nameStart = i;
      while (!isNameEnd(text[i])) i++;
      const name = text.slice(nameStart, i);
      if (name === "") return Result.fail(`empty tag name at offset ${open}`);
      const attributes: Record<string, string> = {};
      for (;;) {
        while (isSpace(text[i])) i++;
        const ch = text[i];
        if (ch === undefined) return Result.fail(`unterminated <${name}> tag at offset ${open}`);
        if (ch === ">") {
          i++;
          break;
        }
        if (ch === "/") {
          if (text[i + 1] !== ">") return Result.fail(`stray "/" in <${name}> at offset ${i}`);
          i += 2;
          break;
        }
        const attrStart = i;
        while (!isNameEnd(text[i])) i++;
        const attr = text.slice(attrStart, i);
        while (isSpace(text[i])) i++;
        if (attr === "" || text[i] !== "=")
          return Result.fail(`attribute without a value in <${name}> at offset ${attrStart}`);
        i++;
        while (isSpace(text[i])) i++;
        const quote = text[i];
        if (quote !== '"' && quote !== "'")
          return Result.fail(`unquoted value for ${attr} in <${name}> at offset ${i}`);
        const close = text.indexOf(quote, i + 1);
        if (close < 0) return Result.fail(`unterminated value for ${attr} in <${name}>`);
        attributes[attr] = decodeEntities(text.slice(i + 1, close));
        i = close + 1;
      }
      if (name === element) found.push(attributes);
    }
    return Result.succeed(found);
  },

  /** The same XML with one tag to a line, each two spaces deeper than the one it is in. */
  indented: (text: string): string => {
    let depth = 0;
    return (text.match(/<!--[\s\S]*?-->|<(?:"[^"]*"|'[^']*'|[^'">])*>|[^<]+/g) ?? [])
      .map((piece) => piece.trim())
      .filter((piece) => piece !== "")
      .map((piece) => {
        if (piece.startsWith("</")) depth = Math.max(0, depth - 1);
        const line = "  ".repeat(depth) + piece;
        if (/^<[^/?!]/.test(piece) && !piece.endsWith("/>")) depth += 1;
        return line;
      })
      .join("\n");
  },
} as const;
