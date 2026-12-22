import { Film, Image, type LucideIcon, Music, Radio, Tv } from "lucide-react";
import type { MediaKind } from "~/client/library";

/** The icon a library is listed with; a pin saved with an unknown type draws as a film. */
export function libraryIcon(kind: MediaKind | undefined): LucideIcon {
  switch (kind) {
    case "tv":
      return Tv;
    case "music":
      return Music;
    case "liveTv":
      return Radio;
    case "photos":
      return Image;
    case "movies":
    case undefined:
      return Film;
  }
}
