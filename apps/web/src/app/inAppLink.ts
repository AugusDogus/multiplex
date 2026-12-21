/** The parts of a click that decide who handles an in-app link. */
type LinkClick = {
  readonly button: number;
  readonly metaKey: boolean;
  readonly ctrlKey: boolean;
  readonly shiftKey: boolean;
  readonly altKey: boolean;
  readonly defaultPrevented: boolean;
  readonly preventDefault: () => void;
};

/**
 * Navigation rendered as real `<a href>` links, so addresses are visible, copyable and open in a
 * new tab. A plain primary click stays in the app; modified or middle clicks go to the browser.
 */
export const InAppLink = {
  follow: (event: LinkClick, navigate: () => void) => {
    if (
      event.defaultPrevented ||
      event.button !== 0 ||
      event.metaKey ||
      event.ctrlKey ||
      event.shiftKey ||
      event.altKey
    )
      return;
    event.preventDefault();
    navigate();
  },
} as const;
