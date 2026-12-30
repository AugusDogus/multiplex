import { useState } from "react";
import { cn } from "~/lib/utils";
import { type Console, consoles } from "./consoleScenes";
import { statusUrl } from "./Site";

/** The corner with the TV, with one console at a time plugged into it. */
export function Consoles() {
  const [chosen, setChosen] = useState<Console>(consoles[0]);
  return (
    <section id="consoles" aria-labelledby="consoles-title" className="site-den">
      <div className="site-den-picture">
        {consoles.map((one) => (
          <div
            key={one.name}
            data-shown={one === chosen ? "" : undefined}
            className={cn("site-corner", one.television === "tube" ? "site-tube" : "site-flat")}
          >
            <img src={one.scene} alt="" loading="lazy" />
            <span>
              <img
                src={one.home}
                alt={one === chosen ? `Multiplex on a ${one.name}` : ""}
                loading="lazy"
              />
            </span>
          </div>
        ))}
      </div>
      <div className="site-den-words">
        <h2 id="consoles-title" aria-live="polite" className="site-title">
          Even on {one(chosen)}.
        </h2>
        <div role="group" aria-label="Console" className="site-channels">
          {consoles.map((console) => (
            <button
              key={console.name}
              type="button"
              aria-pressed={console === chosen}
              onClick={() => setChosen(console)}
            >
              {console.name}
            </button>
          ))}
        </div>
        <p className="site-note">
          {chosen.video}, in an emulator so far. <a href={statusUrl}>Status</a>
        </p>
      </div>
    </section>
  );
}

const one = ({ name }: Console) => `${/^[AEIOUX]/.test(name) ? "an" : "a"} ${name}`;
