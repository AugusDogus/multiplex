import { Command } from "lucide-react";
import { type ReactNode, useEffect } from "react";
import { notPlex } from "~/components/v1/SignIn";

export { notPlex };

export const sourceUrl = "https://github.com/AugusDogus/multiplex";
export const statusUrl = `${sourceUrl}/blob/main/docs/status.md`;
export const creditsUrl = `${sourceUrl}/blob/main/apps/web/src/site/pictures/CREDITS.md`;

const width = "mx-auto w-full max-w-5xl px-5 sm:px-8";

export function Wordmark() {
  return (
    <a href="/" className="flex items-center gap-2 text-lg font-semibold tracking-tight">
      <Command aria-hidden="true" className="size-5" />
      Multiplex
    </a>
  );
}

export function GitHubMark() {
  return (
    <svg viewBox="0 0 16 16" fill="currentColor" aria-hidden="true" className="size-5">
      <path d="M8 0C3.58 0 0 3.58 0 8c0 3.54 2.29 6.53 5.47 7.59.4.07.55-.17.55-.38 0-.19-.01-.82-.01-1.49-2.01.37-2.53-.49-2.69-.94-.09-.23-.48-.94-.82-1.13-.28-.15-.68-.52-.01-.53.63-.01 1.08.58 1.23.82.72 1.21 1.87.87 2.33.66.07-.52.28-.87.51-1.07-1.78-.2-3.64-.89-3.64-3.95 0-.87.31-1.59.82-2.15-.08-.2-.36-1.02.08-2.12 0 0 .67-.21 2.2.82.64-.18 1.32-.27 2-.27s1.36.09 2 .27c1.53-1.04 2.2-.82 2.2-.82.44 1.1.16 1.92.08 2.12.51.56.82 1.27.82 2.15 0 3.07-1.87 3.75-3.65 3.95.29.25.54.73.54 1.48 0 1.07-.01 1.93-.01 2.2 0 .21.15.46.55.38A8.01 8.01 0 0 0 16 8c0-4.42-3.58-8-8-8Z" />
    </svg>
  );
}

/** The frame of every page that opens without signing in. */
function Site(props: { readonly title?: string; readonly children: ReactNode }) {
  const { title } = props;
  useEffect(() => {
    if (title === undefined) return;
    const before = document.title;
    document.title = `${title} | Multiplex`;
    return () => {
      document.title = before;
    };
  }, [title]);
  return (
    <div className="flex min-h-svh flex-col">
      <header className={`${width} flex items-center justify-between gap-4 py-6`}>
        <Wordmark />
        <a href={sourceUrl} aria-label="Multiplex on GitHub" className="-m-2 p-2">
          <GitHubMark />
        </a>
      </header>
      <main className={`${width} flex-1`}>{props.children}</main>
      <footer
        className={`${width} text-muted-foreground flex flex-col items-center gap-3 py-16 text-center text-sm`}
      >
        <nav aria-label="Site" className="flex items-center gap-3">
          <Command aria-hidden="true" className="size-4" />
          <a href="/about" className="hover:text-foreground underline underline-offset-4">
            About
          </a>
          <a href="/privacy" className="hover:text-foreground underline underline-offset-4">
            Privacy
          </a>
        </nav>
        <p className="text-xs leading-5 text-balance">{notPlex}</p>
      </footer>
    </div>
  );
}

/** A page of text: one heading, then sections. */
export function TextPage(props: {
  readonly title: string;
  readonly lead: ReactNode;
  readonly children?: ReactNode;
}) {
  return (
    <Site title={props.title}>
      <article className="flex max-w-2xl flex-col gap-12 pt-10 pb-16 sm:pt-20">
        <header className="flex flex-col gap-5">
          <h1 className="text-4xl font-semibold tracking-tight text-balance sm:text-5xl">
            {props.title}
          </h1>
          <div className="text-lg leading-8 text-pretty">{props.lead}</div>
        </header>
        {props.children}
      </article>
    </Site>
  );
}

export function TextSection(props: { readonly title: string; readonly children: ReactNode }) {
  return (
    <section className="flex flex-col gap-4">
      <h2 className="text-xl font-semibold tracking-tight">{props.title}</h2>
      <div className="text-muted-foreground flex flex-col gap-4 leading-7 text-pretty">
        {props.children}
      </div>
    </section>
  );
}

/** What is what, one per line: a name and what there is to say about it. */
export function Facts(props: {
  readonly facts: readonly { readonly name: string; readonly says: ReactNode }[];
}) {
  return (
    <dl className="divide-border divide-y border-y">
      {props.facts.map(({ name, says }) => (
        <div key={name} className="grid gap-1 py-4 sm:grid-cols-[14rem_1fr] sm:gap-8">
          <dt className="text-foreground leading-7 font-medium">{name}</dt>
          <dd className="text-muted-foreground leading-7 text-pretty">{says}</dd>
        </div>
      ))}
    </dl>
  );
}

export function TextLink(props: { readonly href: string; readonly children: ReactNode }) {
  return (
    <a href={props.href} className="text-foreground underline underline-offset-4">
      {props.children}
    </a>
  );
}
