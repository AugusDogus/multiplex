import { afterEach, describe, expect, spyOn, test } from "bun:test";
import { Effect, Result } from "effect";
import { ClientIdentity, Endpoints } from "./config";
import { HomePinRejected, HttpStatusError, XmlMalformed } from "./errors";
import { Friends, Home, type HomeUser } from "./home";
import { Xml } from "./xml";

const live = { endpoints: Endpoints.live(), identity: ClientIdentity.make("home-test") };
const emulator = {
  endpoints: Endpoints.emulator("http://127.0.0.1:32401"),
  identity: ClientIdentity.make("home-test"),
};

type Call = { readonly url: URL; readonly init: RequestInit | undefined };
let restore: (() => void) | undefined;
afterEach(() => {
  restore?.();
  restore = undefined;
});
function stub(respond: (url: URL) => Response) {
  const calls: Call[] = [];
  const fake = (input: RequestInfo | URL, init?: RequestInit) => {
    const url = new URL(input instanceof Request ? input.url : String(input));
    calls.push({ url, init });
    return Promise.resolve(respond(url));
  };
  const spy = spyOn(globalThis, "fetch").mockImplementation(
    Object.assign(fake, { preconnect: globalThis.fetch.preconnect }),
  );
  restore = () => spy.mockRestore();
  return calls;
}
const run = <A, E>(effect: Effect.Effect<A, E>) => Effect.runPromise(Effect.result(effect));

const kid: HomeUser = {
  id: 2,
  uuid: "kid-uuid",
  title: "kid",
  friendlyName: "Kiddo",
  protected: true,
  admin: false,
  restricted: true,
};

describe("Plex Home", () => {
  test("lists profiles from plex.tv with the account token", async () => {
    const calls = stub(() =>
      Response.json({
        id: 9,
        name: "The Family",
        users: [
          {
            id: 1,
            uuid: "owner-uuid",
            title: "owner",
            username: "owner",
            friendlyName: null,
            thumb: "https://plex.tv/users/owner/avatar",
            protected: false,
            admin: true,
            restricted: false,
          },
          kid,
        ],
      }),
    );
    const home = Result.getOrThrow(await run(Home.users(live, "account-token")));
    expect(calls[0]?.url.href).toBe("https://plex.tv/api/v2/home/users");
    expect(new Headers(calls[0]?.init?.headers).get("X-Plex-Token")).toBe("account-token");
    if (home.kind !== "Home") throw new Error("expected a home");
    expect(home.name).toBe("The Family");
    expect(home.users.map(Home.label)).toEqual(["owner", "Kiddo"]);
    expect(home.users[1]?.protected).toBe(true);
  });

  test("an account outside a Plex Home is NoHome, not an error", async () => {
    stub(() => new Response("not found", { status: 404 }));
    expect(Result.getOrThrow(await run(Home.users(emulator, "t")))).toEqual({ kind: "NoHome" });
  });

  test("switching posts to the profile with its PIN and returns the profile token", async () => {
    const calls = stub(() => Response.json({ authToken: "kid-token", id: 2 }));
    const token = Result.getOrThrow(await run(Home.switchUser(live, "account-token", kid, "1234")));
    expect(token).toBe("kid-token");
    expect(calls[0]?.init?.method).toBe("POST");
    expect(calls[0]?.url.pathname).toBe("/api/v2/home/users/kid-uuid/switch");
    expect(calls[0]?.url.searchParams.get("pin")).toBe("1234");
  });

  test("a wrong PIN is HomePinRejected and says the session is untouched", async () => {
    stub(() => new Response("", { status: 401 }));
    const result = await run(Home.switchUser(live, "account-token", kid, "0000"));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(HomePinRejected);
    expect(Result.isFailure(result) && result.failure.message).toContain("still signed in");
  });

  test("an unprotected profile switches without a pin parameter", async () => {
    const calls = stub(() => Response.json({ authToken: "t2" }));
    await run(Home.switchUser(live, "account-token", { ...kid, protected: false }));
    expect(calls[0]?.url.searchParams.has("pin")).toBe(false);
  });
});

describe("Plex friends", () => {
  const xml = `<?xml version="1.0" encoding="UTF-8"?>
<!-- friends -->
<MediaContainer friendlyName="myPlex" size="3">
  <User id="101" title="Ann &amp; Co" username="ann" thumb="https://plex.tv/users/a/avatar">
    <Server id="1" name="Ann's server" />
  </User>
  <User id='102' title="Bo&#39;s &#x26; more" thumb="http://insecure/avatar"/>
  <User title="no id" />
</MediaContainer>`;

  test("decodes <User> attributes with entities, skipping entries without an id", () => {
    const { friends, guestIds } = Result.getOrThrow(Friends.parse(xml));
    expect(guestIds.size).toBe(0);
    expect(friends).toEqual([
      { id: 101, title: "Ann & Co", username: "ann", thumb: "https://plex.tv/users/a/avatar" },
      { id: 102, title: "Bo's & more", thumb: "http://insecure/avatar" },
    ]);
    expect(friends.map(Friends.avatar)).toEqual(["https://plex.tv/users/a/avatar", undefined]);
  });

  test("malformed XML is a failure, never a partial guess", () => {
    expect(Result.isFailure(Xml.elements('<User id="1 title="x" />', "User"))).toBe(true);
    expect(Result.isFailure(Xml.elements("<User id=1 />", "User"))).toBe(true);
    expect(Result.isFailure(Xml.elements("<!-- open", "User"))).toBe(true);
    expect(Result.getOrThrow(Xml.elements("<![CDATA[<User id='9' title='x'/>]]>", "User"))).toEqual(
      [],
    );
  });

  test("lists friends from plex.tv/api/users as XML", async () => {
    const calls = stub(() => new Response(xml, { headers: { "content-type": "application/xml" } }));
    const friends = Result.getOrThrow(await run(Friends.list(live, "account-token")));
    expect(friends.map((f) => f.title)).toEqual(["Ann & Co", "Bo's & more"]);
    expect(calls[0]?.url.href).toBe("https://plex.tv/api/users");
    expect(new Headers(calls[0]?.init?.headers).get("Accept")).toBe("application/xml");
  });

  test("the emulator has no friends API: a 404 there is an empty list; live surfaces it", async () => {
    stub(() => new Response("", { status: 404 }));
    expect(Result.getOrThrow(await run(Friends.list(emulator, "t")))).toEqual([]);
    const result = await run(Friends.list(live, "t"));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(HttpStatusError);
  });

  test("unreadable XML from plex.tv is XmlMalformed", async () => {
    stub(() => new Response("<User id="));
    const result = await run(Friends.list(live, "t"));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(XmlMalformed);
  });
});

describe("Plex friends from both sources", () => {
  const usersXml = `<MediaContainer size="3">
  <User id="81" title="Sam &amp; Jo" username="samjo" thumb="https://plex.tv/users/81/avatar" />
  <User id="82" title="Alex" username="alex" />
  <User id="99" title="Guest" username="guest" guest="1" />
</MediaContainer>`;
  const community = {
    data: {
      allFriendsV2: [
        {
          user: {
            id: "uuid-81",
            idRaw: 81,
            username: "samjo",
            displayName: "Sam (community)",
            avatar: "https://plex.tv/users/81/other",
          },
          createdAt: "2024-01-01T00:00:00Z",
        },
        {
          user: { id: "uuid-83", idRaw: "83", username: "jordan", displayName: "Jordan" },
          createdAt: "2024-01-02T00:00:00Z",
        },
        {
          user: { id: "uuid-99", idRaw: 99, username: "guest", displayName: "Guest" },
          createdAt: "2024-01-03T00:00:00Z",
        },
        { user: { id: "uuid-85", username: "no numeric id" } },
        { user: { id: "uuid-86", idRaw: 86, displayName: "", username: null } },
      ],
    },
  };
  const both = (url: URL) =>
    url.pathname === "/api/users"
      ? new Response(usersXml, { headers: { "content-type": "application/xml" } })
      : Response.json(community);

  test("parse keeps the Home Guest's id apart from the friends", () => {
    const { friends, guestIds } = Result.getOrThrow(Friends.parse(usersXml));
    expect(friends.map((f) => f.id)).toEqual([81, 82]);
    expect([...guestIds]).toEqual([99]);
  });

  test("merges plex.tv and Community friends by account id, without the Home Guest", async () => {
    const calls = stub(both);
    const friends = Result.getOrThrow(await run(Friends.list(live, "account-token")));
    expect(friends).toEqual([
      { id: 81, title: "Sam & Jo", username: "samjo", thumb: "https://plex.tv/users/81/avatar" },
      { id: 82, title: "Alex", username: "alex" },
      { id: 83, title: "Jordan", username: "jordan" },
    ]);
    const graphql = calls.find((c) => c.url.href === "https://community.plex.tv/api");
    expect(graphql?.init?.method).toBe("POST");
    expect(new Headers(graphql?.init?.headers).get("X-Plex-Token")).toBe("account-token");
    expect(new Headers(graphql?.init?.headers).get("Content-Type")).toBe("application/json");
    expect(JSON.parse(String(graphql?.init?.body))).toEqual({
      query:
        "query GetAllFriends { allFriendsV2 { user { avatar displayName id username idRaw } createdAt } }",
      operationName: "GetAllFriends",
    });
  });

  test("the emulator's Community API lives at <origin>/community/api", async () => {
    const calls = stub(both);
    await run(Friends.list(emulator, "t"));
    expect(calls.map((c) => c.url.href).toSorted()).toEqual([
      "http://127.0.0.1:32401/api/users",
      "http://127.0.0.1:32401/community/api",
    ]);
  });

  test("when Community fails, plex.tv friends still come back", async () => {
    stub((url) => (url.pathname === "/api/users" ? both(url) : new Response("", { status: 502 })));
    const friends = Result.getOrThrow(await run(Friends.list(live, "t")));
    expect(friends.map((f) => f.id)).toEqual([81, 82]);
  });

  test("when plex.tv fails, Community friends still come back", async () => {
    stub((url) => (url.pathname === "/api/users" ? new Response("", { status: 503 }) : both(url)));
    const friends = Result.getOrThrow(await run(Friends.list(live, "t")));
    expect(friends.map((f) => [f.id, f.title])).toEqual([
      [81, "Sam (community)"],
      [83, "Jordan"],
      [99, "Guest"],
    ]);
  });

  test("when both fail, the plex.tv failure is reported", async () => {
    stub(() => new Response("", { status: 500 }));
    const result = await run(Friends.list(live, "t"));
    expect(Result.isFailure(result) && result.failure).toBeInstanceOf(HttpStatusError);
    expect(Result.isFailure(result) && result.failure).toMatchObject({
      detail: expect.stringContaining("List Plex friends"),
    });
  });

  test("merge keeps plex.tv's entry of a duplicated id and drops plex.tv's Home Guest", () => {
    expect(
      Friends.merge({ friends: [{ id: 1, title: "A" }], guestIds: new Set([3]) }, [
        { id: 3, title: "Guest" },
        { id: 1, title: "B" },
        { id: 2, title: "C" },
      ]),
    ).toEqual([
      { id: 1, title: "A" },
      { id: 2, title: "C" },
    ]);
  });
});
