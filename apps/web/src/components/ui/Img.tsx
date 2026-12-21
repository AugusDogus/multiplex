import {
  createContext,
  type ImgHTMLAttributes,
  type ReactNode,
  useContext,
  useEffect,
  useState,
} from "react";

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

type ImgProps = Omit<ImgHTMLAttributes<HTMLImageElement>, "src"> & {
  readonly src: string;
  /** Shown until the image has loaded, and if it cannot be. */
  readonly fallback?: ReactNode;
};

/** An `<img>` whose `src` comes from the nearest {@link ImageSource}. */
export function Img(props: ImgProps) {
  const { src, fallback = null, ...rest } = props;
  const source = useContext(ImageSourceContext);
  const [shown, setShown] = useState(() => ({ src, url: source.peek(src) }));
  useEffect(() => {
    let live = true;
    setShown({ src, url: source.peek(src) });
    void source.acquire(src).then((url) => {
      if (live) setShown({ src, url });
    });
    return () => {
      live = false;
      source.release(src);
    };
  }, [source, src]);
  const url = shown.src === src ? shown.url : source.peek(src);
  return url === undefined ? fallback : <img {...rest} src={url} />;
}
