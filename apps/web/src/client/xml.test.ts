import { expect, test } from "bun:test";
import { Xml } from "./xml";

test("indents each tag under the one it is in", () => {
  const text = `<?xml version="1.0"?>
<MediaContainer size="1"><Video title="A > B"><Media id="1" /><Summary>Hi</Summary></Video>
</MediaContainer>`;
  expect(Xml.indented(text)).toBe(`<?xml version="1.0"?>
<MediaContainer size="1">
  <Video title="A > B">
    <Media id="1" />
    <Summary>
      Hi
    </Summary>
  </Video>
</MediaContainer>`);
});
