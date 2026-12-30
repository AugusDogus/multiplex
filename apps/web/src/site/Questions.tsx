import type { ReactNode } from "react";
import { statusUrl } from "./Site";

const questions: readonly { readonly asks: string; readonly says: ReactNode }[] = [
  {
    asks: "What do my friends need?",
    says: "A Plex account, and access to your server. To watch away from your home network, Plex wants one pass: Plex Pass for you, which covers everybody, or a Remote Watch Pass for each of them.",
  },
  {
    asks: "Is there an app for my phone, TV or console?",
    says: (
      <>
        Not to download yet. The code for all of them is on GitHub.{" "}
        <a href={statusUrl}>How far each app is</a>
      </>
    ),
  },
  {
    asks: "Where does my Plex sign-in go?",
    says: (
      <>
        Straight to Plex. It is kept in this browser and never sent to us.{" "}
        <a href="/privacy">Privacy</a>
      </>
    ),
  },
];

export function Questions() {
  return (
    <section id="questions" aria-labelledby="questions-title" className="site-questions">
      <h2 id="questions-title" className="site-title">
        Questions
      </h2>
      <div>
        {questions.map(({ asks, says }) => (
          <details key={asks} name="questions">
            <summary>{asks}</summary>
            <p>{says}</p>
          </details>
        ))}
      </div>
    </section>
  );
}
