import type { MediaItem } from "~/client/library";

/** The open films of the demo. `pictures/CREDITS.md` says whose they are. */
const films = [
  {
    slug: "caminandes-3",
    title: "Caminandes: Llamigos",
    year: 2016,
    seconds: 150,
    director: "Pablo Vazquez",
    genre: "Comedy",
    summary:
      "It is winter in Patagonia, and Koro the llama has to fight for a single berry. This time he is not alone.",
  },
  {
    slug: "sintel",
    title: "Sintel",
    year: 2010,
    seconds: 888,
    director: "Colin Levy",
    genre: "Fantasy",
    summary:
      "A young woman called Sintel travels through snow and desert to find the small dragon she once nursed back to health.",
    resume: 341,
  },
  {
    slug: "spring",
    title: "Spring",
    year: 2019,
    seconds: 464,
    director: "Andy Goralczyk",
    genre: "Fantasy",
    summary:
      "A shepherd girl and her dog face ancient spirits in order to continue the cycle of life.",
    resume: 170,
  },
  {
    slug: "sprite-fright",
    title: "Sprite Fright",
    year: 2021,
    seconds: 630,
    director: "Matthew Luhn",
    genre: "Comedy",
    summary:
      "A group of rowdy teenagers trek into an isolated forest and discover peaceful mushroom creatures that turn out to be an unexpected force of nature.",
    resume: 430,
  },
  {
    slug: "charge",
    title: "Charge",
    year: 2022,
    seconds: 265,
    director: "Hjalti Hjálmarsson",
    genre: "Science Fiction",
    summary:
      "In an energy-scarce dystopia, an old destitute man breaks into a battery factory and is confronted by a deadly security droid.",
    resume: 60,
  },
  {
    slug: "singularity",
    title: "Singularity",
    year: 2026,
    seconds: 480,
    director: "Andy Goralczyk",
    genre: "Science Fiction",
    summary:
      "When an ominous cosmic event swallows his icy home, a small space critter must find refuge among a group of luminous creatures.",
  },
  {
    slug: "cosmos-laundromat",
    title: "Cosmos Laundromat",
    year: 2015,
    seconds: 730,
    director: "Mathieu Auvray",
    genre: "Fantasy",
    summary:
      "On a desolate island, a sheep named Franck meets a quirky salesman who offers him the gift of a lifetime.",
  },
  {
    slug: "big-buck-bunny",
    title: "Big Buck Bunny",
    year: 2008,
    seconds: 596,
    director: "Sacha Goedegebure",
    genre: "Comedy",
    summary: "A big rabbit meets three bullying rodents and decides to teach them a lesson.",
  },
  {
    slug: "tears-of-steel",
    title: "Tears of Steel",
    year: 2012,
    seconds: 734,
    director: "Ian Hubert",
    genre: "Science Fiction",
    summary:
      "A group of warriors and scientists gather in Amsterdam to stage a crucial event from the past, in a desperate attempt to rescue the world from destructive robots.",
  },
  {
    slug: "elephants-dream",
    title: "Elephants Dream",
    year: 2006,
    seconds: 653,
    director: "Bassam Kurdali",
    genre: "Fantasy",
    summary:
      "Two men explore a strange and seemingly infinite machine, and do not agree about what they see.",
  },
  {
    slug: "glass-half",
    title: "Glass Half",
    year: 2015,
    seconds: 193,
    director: "Beorn Leonard",
    genre: "Comedy",
    summary:
      "Two amateur art critics meet in a gallery and argue passionately about the pieces they see.",
  },
  {
    slug: "caminandes-2",
    title: "Caminandes: Gran Dillama",
    year: 2013,
    seconds: 146,
    director: "Pablo Vazquez",
    genre: "Comedy",
    summary: "Koro the stubborn llama wants to get to the other side of a fence.",
  },
] as const;

/** Where {@link demoClient} finds a picture. */
export const picturePath = (slug: string, kind: "poster" | "wide") => `/demo/${slug}/${kind}`;

export const demoFilms: readonly MediaItem[] = films.map((film) => ({
  ratingKey: film.slug,
  key: `/library/metadata/${film.slug}`,
  type: "movie",
  title: film.title,
  year: film.year,
  duration: film.seconds * 1000,
  summary: film.summary,
  thumb: picturePath(film.slug, "poster"),
  art: picturePath(film.slug, "wide"),
  Director: [{ tag: film.director }],
  Genre: [{ tag: film.genre }],
  Media: [
    {
      Part: [
        {
          key: "",
          Stream: [
            {
              id: 1,
              streamType: 1,
              codec: "h264",
              width: 1920,
              height: 1080,
              displayTitle: "1080p (H.264)",
              selected: true,
            },
            { id: 2, streamType: 2, displayTitle: "Stereo (AAC)", selected: true },
          ],
        },
      ],
    },
  ],
  ...("resume" in film ? { viewOffset: film.resume * 1000 } : {}),
}));
