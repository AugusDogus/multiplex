import phone from "./pictures/download-phone.webp";
import train from "./pictures/train.webp";

/** A film for the way, on a night train. */
export function Downloads() {
  return (
    <section aria-labelledby="downloads-title" className="site-scene">
      <div className="site-scene-picture">
        <img src={train} alt="" loading="lazy" />
        <span className="site-train-screen">
          <img src={phone} alt="A film in Multiplex on a phone, 36% downloaded" loading="lazy" />
        </span>
      </div>
      <div className="site-scene-words">
        <h2 id="downloads-title" className="site-title">
          Downloads that finish.
        </h2>
        <p className="site-says">
          Lose the connection or restart your phone, and they pick up where they stopped.
        </p>
      </div>
    </section>
  );
}
