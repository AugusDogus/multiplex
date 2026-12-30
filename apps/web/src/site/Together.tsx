import { Building } from "./Building";

/** The house where every home watches the same film. */
export function Together() {
  return (
    <section id="together" aria-labelledby="together-title" className="site-together">
      <div>
        <h2 id="together-title" className="site-title">
          Watch together.
        </h2>
        <p className="site-says">
          Start a room and invite friends from Plex. When one of you pauses, everyone does.
        </p>
      </div>
      <Building />
    </section>
  );
}
