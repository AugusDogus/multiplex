import { TextLink, TextPage } from "./Site";

export function NotFound() {
  return (
    <TextPage
      title="There is no page here"
      lead={
        <>
          Nothing lives at{" "}
          <code className="bg-muted rounded-sm px-1.5 py-0.5 text-base break-all">
            {window.location.pathname}
          </code>
          . The link may be cut off or mistyped.
        </>
      }
    >
      <p>
        <TextLink href="/">Go to Multiplex</TextLink>
      </p>
    </TextPage>
  );
}
