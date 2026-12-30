/**
 * Every poster grid, and the skeleton of one, lines up on the same columns: three on a phone, as
 * many as fit elsewhere.
 */
export const gridClass =
  "grid grid-cols-3 gap-x-3 gap-y-5 sm:grid-cols-[repeat(auto-fill,minmax(160px,1fr))] sm:gap-x-4 [&_.mpx-tile]:w-full";
