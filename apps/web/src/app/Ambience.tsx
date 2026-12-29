import { type ReactNode, useEffect, useRef, useState } from "react";
import { watchLight } from "./ambientLight";

type Light = { readonly id: number; readonly src: string };

/**
 * A page of posters in the light of one of them. The picture lies far out of focus behind the top
 * of the page and the header, and fades into the theme's own background.
 */
export function Ambience(props: { readonly className?: string; readonly children: ReactNode }) {
  const page = useRef<HTMLDivElement>(null);
  /** The light now, and under it the one it fades over. */
  const [lights, setLights] = useState<readonly Light[]>([]);

  useEffect(() => {
    if (page.current === null) return;
    return watchLight(page.current, (src) =>
      setLights((now) => {
        const last = now.at(-1);
        return last?.src === src ? now : [...now.slice(-1), { id: (last?.id ?? 0) + 1, src }];
      }),
    );
  }, []);

  return (
    <div ref={page} data-ambience="" className={props.className}>
      <div aria-hidden="true" className="ambience">
        {lights.map(({ id, src }) => (
          <img key={id} src={src} alt="" />
        ))}
      </div>
      {props.children}
    </div>
  );
}
