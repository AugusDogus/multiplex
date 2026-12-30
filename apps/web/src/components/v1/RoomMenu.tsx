import { MoreHorizontal, Play, Trash2 } from "lucide-react";
import { useState } from "react";
import { Button } from "~/components/ui/button";
import { Menu, MenuItem, MenuPopup, MenuTrigger } from "~/components/ui/menu";
import { cn } from "~/lib/utils";

/** Join and Remove for a room in a list, which takes it away once it is removed. */
export function RoomMenu(props: {
  readonly title: string;
  /** Over a poster it shows when it may be wanted, and has to be seen on any picture. */
  readonly place: "Poster" | "Row";
  readonly onJoin: () => void;
  /** Resolves to whether this account is out of the room. */
  readonly onRemove: () => Promise<boolean>;
}) {
  const [isOpen, setIsOpen] = useState(false);
  const [isRemoving, setIsRemoving] = useState(false);
  const isOnPoster = props.place === "Poster";
  async function remove() {
    setIsRemoving(true);
    if (!(await props.onRemove())) setIsRemoving(false);
  }
  return (
    <div
      className={cn(
        isOnPoster &&
          "absolute top-1.5 right-1.5 z-20 flex transition-opacity duration-150 ease-out md:top-2 md:right-2",
        isOnPoster &&
          !isOpen &&
          !isRemoving &&
          "md:pointer-fine:pointer-events-none md:pointer-fine:opacity-0 md:pointer-fine:group-focus-within:pointer-events-auto md:pointer-fine:group-focus-within:opacity-100 md:pointer-fine:group-hover:pointer-events-auto md:pointer-fine:group-hover:opacity-100",
      )}
    >
      <Menu open={isOpen} onOpenChange={setIsOpen}>
        <MenuTrigger
          render={
            <Button
              type="button"
              variant={isOnPoster ? "glass" : "ghost"}
              size={isOnPoster ? "icon-sm" : "icon"}
              loading={isRemoving}
              aria-label={`Options for ${props.title}`}
              className={cn(
                isOnPoster &&
                  "rounded-full shadow-lg max-md:size-7 max-md:after:absolute max-md:after:-inset-2",
              )}
            />
          }
        >
          <MoreHorizontal />
        </MenuTrigger>
        <MenuPopup align="end">
          <MenuItem onClick={props.onJoin}>
            <Play />
            Join
          </MenuItem>
          <MenuItem variant="destructive" onClick={() => void remove()}>
            <Trash2 />
            Remove
          </MenuItem>
        </MenuPopup>
      </Menu>
    </div>
  );
}
