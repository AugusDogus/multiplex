import { type ReactNode, useEffect, useId, useRef } from "react";

export type SheetPlacement = "bottom" | "side";

export type SheetProps = {
  readonly open: boolean;
  readonly onClose: () => void;
  readonly title: string;
  /** Bottom sheet for details and room creation, side drawer for chat and settings. */
  readonly placement: SheetPlacement;
  readonly children: ReactNode;
};

/**
 * Modal sheet on the native `<dialog>`: focus trap, Escape and inert background come
 * from the platform. Clicking the scrim closes it.
 */
export function Sheet(props: SheetProps) {
  const dialog = useRef<HTMLDialogElement>(null);
  const titleId = useId();
  const { open } = props;

  useEffect(() => {
    const el = dialog.current;
    if (!el) return;
    if (open && !el.open) el.showModal();
    if (!open && el.open) el.close();
  }, [open]);

  return (
    <dialog
      ref={dialog}
      className="mpx-sheet"
      data-placement={props.placement}
      aria-labelledby={titleId}
      onCancel={(event) => {
        event.preventDefault();
        props.onClose();
      }}
      onClick={(event) => {
        if (event.target === event.currentTarget) props.onClose();
      }}
    >
      {open ? (
        <div className="mpx-sheet__panel">
          <header className="mpx-sheet__header">
            <h2 id={titleId}>{props.title}</h2>
            <button
              type="button"
              className="mpx-icon-button"
              onClick={props.onClose}
              aria-label="Close"
            >
              ✕
            </button>
          </header>
          <div className="mpx-sheet__body">{props.children}</div>
        </div>
      ) : null}
    </dialog>
  );
}
