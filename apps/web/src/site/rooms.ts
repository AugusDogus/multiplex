import dog from "./pictures/room-dog.webp";
import laptop from "./pictures/room-laptop.webp";
import phone from "./pictures/room-phone.webp";
import tablet from "./pictures/room-tablet.webp";
import tube from "./pictures/room-tube.webp";
import tv from "./pictures/room-tv.webp";

export type Room = {
  readonly name: string;
  readonly picture: string;
  /** Where the painting shows the film, in percent of the painting. */
  readonly screen: {
    readonly left: number;
    readonly top: number;
    readonly width: number;
    readonly height: number;
  };
  /** How round the screen's corners are, in percent of its width. */
  readonly corner: number;
  /** How wide the film is drawn. An old TV gets the small picture that its console plays. */
  readonly pixels: number;
};

/** From the top floor down, left before right. */
export const rooms: readonly Room[] = [
  {
    name: "living room",
    picture: tv,
    screen: { left: 42.31, top: 29.33, width: 40.06, height: 34.5 },
    corner: 0,
    pixels: 640,
  },
  {
    name: "bedroom",
    picture: tablet,
    screen: { left: 34.29, top: 26.44, width: 32.21, height: 35.22 },
    corner: 0.6,
    pixels: 640,
  },
  {
    name: "den",
    picture: tube,
    screen: { left: 34.13, top: 27.64, width: 31.73, height: 35.46 },
    corner: 1.8,
    pixels: 320,
  },
  {
    name: "kitchen",
    picture: laptop,
    screen: { left: 21.79, top: 46.51, width: 31.97, height: 30.41 },
    corner: 0,
    pixels: 480,
  },
  {
    name: "bunk bed",
    picture: phone,
    screen: { left: 34.7, top: 37.26, width: 30.53, height: 25.72 },
    corner: 0,
    pixels: 480,
  },
  {
    name: "study",
    picture: dog,
    screen: { left: 45.91, top: 30.17, width: 37.74, height: 31.85 },
    corner: 0,
    pixels: 640,
  },
];
