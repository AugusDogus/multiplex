/**
 * Every poster grid, and the skeleton of one, lines up on the same columns: three on a phone, as
 * many as fit elsewhere.
 */
export const gridClass =
  "grid grid-cols-3 gap-x-3 gap-y-5 sm:grid-cols-[repeat(auto-fill,minmax(160px,1fr))] sm:gap-x-4 [&_.mpx-tile]:w-full";

/** The same for the tiles of a library's categories. */
export const categoryGridClass = "grid grid-cols-1 gap-4 sm:grid-cols-2 lg:grid-cols-3";

/** And for the smaller ones on the Search page. */
export const tileGridClass = "grid grid-cols-2 gap-2.5 sm:grid-cols-3";
