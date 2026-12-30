import dreamcast from "./pictures/console-dreamcast.webp";
import gamecube from "./pictures/console-gamecube.webp";
import ps2 from "./pictures/console-ps2.webp";
import ps3 from "./pictures/console-ps3.webp";
import ps4 from "./pictures/console-ps4.webp";
import nintendoSwitch from "./pictures/console-switch.webp";
import wii from "./pictures/console-wii.webp";
import xbox from "./pictures/console-xbox.webp";
import dreamcastScene from "./pictures/den-dreamcast.webp";
import gamecubeScene from "./pictures/den-gamecube.webp";
import ps2Scene from "./pictures/den-ps2.webp";
import ps3Scene from "./pictures/den-ps3.webp";
import ps4Scene from "./pictures/den-ps4.webp";
import switchScene from "./pictures/den-switch.webp";
import wiiScene from "./pictures/den-wii.webp";
import xboxScene from "./pictures/den-xbox.webp";

export type Console = {
  readonly name: string;
  /** The TV that people had with it. */
  readonly television: "tube" | "flat";
  readonly scene: string;
  /** Home of the console app, photographed in an emulator of the console. */
  readonly home: string;
  /** What it plays, as measured in `docs/status.md`. */
  readonly video: string;
};

export const consoles: readonly [Console, ...Console[]] = [
  {
    name: "Dreamcast",
    television: "tube",
    scene: dreamcastScene,
    home: dreamcast,
    video: "Plays 256 × 144 video at 19 frames a second",
  },
  {
    name: "PlayStation 2",
    television: "tube",
    scene: ps2Scene,
    home: ps2,
    video: "Plays 256 × 144 video at 23 frames a second",
  },
  {
    name: "GameCube",
    television: "tube",
    scene: gamecubeScene,
    home: gamecube,
    video: "Plays 320 × 180 video at 23 frames a second",
  },
  {
    name: "Xbox",
    television: "tube",
    scene: xboxScene,
    home: xbox,
    video: "Plays 480 × 270 video",
  },
  {
    name: "Wii",
    television: "flat",
    scene: wiiScene,
    home: wii,
    video: "Plays 320 × 180 video at 23 frames a second",
  },
  {
    name: "PlayStation 3",
    television: "flat",
    scene: ps3Scene,
    home: ps3,
    video: "Plays 480p video at 23 frames a second",
  },
  {
    name: "PlayStation 4",
    television: "flat",
    scene: ps4Scene,
    home: ps4,
    video: "Plays 720p video at 24 frames a second",
  },
  {
    name: "Switch",
    television: "flat",
    scene: switchScene,
    home: nintendoSwitch,
    video: "Plays 720p video",
  },
];
