import { Facts } from "../client/facts";
import type { VerifiedServer } from "../client/discovery";
import type { MediaItem } from "../client/library";
import type { Playlist } from "../client/playlists";
import {
  Dialog,
  DialogDescription,
  DialogHeader,
  DialogPopup,
  DialogTitle,
} from "../components/ui/dialog";
import { AddToPlaylistDialog } from "../components/v1/AddToPlaylistDialog";
import { MediaInfoDialog } from "../components/v1/MediaInfoDialog";
import type { Ready } from "./catalogCache";
import { CommandPalette, ShortcutsDialog } from "./CommandPalette";
import type { Found, PaletteAction } from "./palette";
import type { Modal, Page } from "./page";
import { Invite } from "./People";
import type { Recent } from "./recentSearches";

/** The dialogs that open over any page. */
export function Panels(props: {
  readonly ready: Ready;
  readonly modal: Modal;
  readonly actions: readonly PaletteAction[];
  readonly search: Page["search"];
  readonly recent: Recent;
  readonly onFound: (found: Found) => void;
  readonly onStartRoom: (
    item: MediaItem,
    users: readonly number[],
    server: VerifiedServer,
  ) => Promise<void>;
  /** The item of the playlist panel is in `playlist` now, which `said` tells the viewer. */
  readonly onAdded: (playlist: Playlist, said: string, server: VerifiedServer) => void;
  readonly onClose: () => void;
}) {
  const { modal } = props;
  const { client, session, servers } = props.ready;
  const server = "server" in modal ? modal.server : props.ready.catalog.server;
  return (
    <>
      <Dialog
        open={modal.kind === "Invite"}
        onOpenChange={(isOpen) => {
          if (!isOpen) props.onClose();
        }}
      >
        <DialogPopup className="max-w-lg">
          {modal.kind === "Invite" ? (
            <>
              <DialogHeader>
                <DialogTitle>Watch Together</DialogTitle>
                <DialogDescription>
                  Choose who can join the synchronized session for {Facts.name(modal.item)}.
                </DialogDescription>
              </DialogHeader>
              <Invite
                key={modal.item.ratingKey}
                client={client}
                session={session}
                item={modal.item}
                onStart={(users) => props.onStartRoom(modal.item, users, modal.server)}
                onCancel={props.onClose}
              />
            </>
          ) : null}
        </DialogPopup>
      </Dialog>

      <MediaInfoDialog
        client={client}
        server={server}
        item={modal.kind === "Info" ? modal.item : null}
        open={modal.kind === "Info"}
        onOpenChange={(isOpen) => {
          if (!isOpen) props.onClose();
        }}
      />

      <AddToPlaylistDialog
        client={client}
        server={server}
        item={modal.kind === "Playlist" ? modal.item : null}
        open={modal.kind === "Playlist"}
        onAdded={(playlist, said) => props.onAdded(playlist, said, server)}
        onOpenChange={(isOpen) => {
          if (!isOpen) props.onClose();
        }}
      />

      {modal.kind === "Palette" ? (
        <CommandPalette
          client={client}
          servers={servers}
          actions={props.actions}
          text={props.search.text}
          onText={props.search.setText}
          recent={props.recent}
          onSelect={props.onFound}
          onClose={props.onClose}
        />
      ) : null}
      {modal.kind === "Shortcuts" ? <ShortcutsDialog onClose={props.onClose} /> : null}
    </>
  );
}
