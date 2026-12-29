import { createContext } from "react";

/**
 * Where an `<img>` gets its pixels. Media servers want their token in a header, never in a `src`,
 * so the app provides a source that fetches each URL and hands back a `blob:` URL. `peek` answers
 * synchronously when the source already holds the URL; `release` pairs with every `acquire`.
 */
export type ImageSource = {
  readonly peek: (url: string) => string | undefined;
  readonly acquire: (url: string) => Promise<string | undefined>;
  readonly release: (url: string) => void;
};

/** Without a provider an image loads straight from its URL (stories, tests, plain URLs). */
const direct: ImageSource = {
  peek: (url) => url,
  acquire: (url) => Promise.resolve(url),
  release: () => {},
};

export const ImageSourceContext = createContext<ImageSource>(direct);
