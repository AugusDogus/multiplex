/** How long a pointer rests on a picture before the page takes its light. */
const restMs = 140;

const pictureOf = (target: EventTarget | null): HTMLImageElement | undefined => {
  if (!(target instanceof Element)) return undefined;
  const picture = target.closest(".mpx-tile")?.querySelector("img");
  return picture instanceof HTMLImageElement && picture.naturalWidth > 1 ? picture : undefined;
};

/** How many of the first posters are looked at for the most colorful one. */
const firstPosters = 12;

/** The first posters of a page. Of a long list others may be drawn alone, which tell their place. */
const firstOf = (page: HTMLElement) =>
  [...page.querySelectorAll(".mpx-tile")]
    .slice(0, firstPosters)
    .filter(
      (poster) =>
        Number(poster.closest("[data-place]")?.getAttribute("data-place") ?? 0) < firstPosters,
    );

/** How colorful a picture is, from 0 for greys. A picture that may not be read counts as grey. */
function color(picture: HTMLImageElement): number {
  const side = 8;
  const canvas = document.createElement("canvas");
  canvas.width = side;
  canvas.height = side;
  const brush = canvas.getContext("2d", { willReadFrequently: true });
  if (brush === null) return 0;
  try {
    brush.drawImage(picture, 0, 0, side, side);
    const { data } = brush.getImageData(0, 0, side, side);
    let sum = 0;
    for (let at = 0; at < data.length; at += 4) {
      const [red = 0, green = 0, blue = 0] = data.subarray(at, at + 3);
      sum += Math.max(red, green, blue) - Math.min(red, green, blue);
    }
    return sum;
  } catch {
    return 0;
  }
}

/**
 * Tells which poster on `page` lights it: the most colorful of the first ones, until the viewer
 * points at another or moves the focus there. Listens to the page as a whole, so that no card has
 * to know.
 */
export function watchLight(page: HTMLElement, onLight: (src: string) => void): () => void {
  const calm = window.matchMedia("(prefers-reduced-motion: reduce)");
  let isChosen = false;
  let timer: ReturnType<typeof setTimeout> | undefined;
  const soon = (run: () => void) => {
    clearTimeout(timer);
    timer = setTimeout(run, restMs);
  };

  const light = (picture: HTMLImageElement) => soon(() => onLight(picture.currentSrc));
  /** Once the first posters have stopped coming in. */
  const loaded = ({ target }: Event) => {
    if (isChosen || pictureOf(target) === undefined || !(target instanceof Element)) return;
    const tile = target.closest(".mpx-tile");
    if (tile === null || !firstOf(page).includes(tile)) return;
    soon(() => {
      const [best] = firstOf(page)
        .flatMap((poster) => pictureOf(poster) ?? [])
        .map((picture) => ({ picture, color: color(picture) }))
        .toSorted((a, b) => b.color - a.color);
      if (best !== undefined) onLight(best.picture.currentSrc);
    });
  };
  const choose = (target: EventTarget | null) => {
    const picture = pictureOf(target);
    if (calm.matches || picture === undefined) return;
    isChosen = true;
    light(picture);
  };
  const pointed = (event: PointerEvent) => {
    if (event.pointerType === "mouse") choose(event.target);
  };
  const focused = (event: FocusEvent) => choose(event.target);

  // `load` does not bubble, but it can be caught on its way down.
  page.addEventListener("load", loaded, true);
  page.addEventListener("pointerover", pointed);
  page.addEventListener("focusin", focused);
  return () => {
    clearTimeout(timer);
    page.removeEventListener("load", loaded, true);
    page.removeEventListener("pointerover", pointed);
    page.removeEventListener("focusin", focused);
  };
}
