import mp4 from "./pictures/film.mp4";
import still from "./pictures/film.webp";
import webm from "./pictures/film.webm";

/** The stretch of Caminandes: Llamigos that plays in the building, and the still it opens on. */
export const filmPart = {
  title: "Caminandes: Llamigos",
  /** Where the stretch begins in the whole film, and how long that is, in seconds. */
  from: 70,
  length: 150,
  still,
  webm,
  mp4,
} as const;

export const clock = (seconds: number) =>
  `${Math.floor(seconds / 60)}:${String(Math.floor(seconds % 60)).padStart(2, "0")}`;
