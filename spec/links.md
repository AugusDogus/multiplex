# Links

Every app makes and accepts the same links, on `https://multiplex.gg`.

| Link                                               | Opens                                      |
| -------------------------------------------------- | ------------------------------------------ |
| `/item/<ratingKey>?server=<machineIdentifier>`     | A title: movie, show, season, album, photo |
| `/watch/<ratingKey>?server=<machineIdentifier>`    | The same title, playing                    |
| `/collection/<ratingKey>?title=<name>&server=<id>` | A collection                               |
| `/playlist/<ratingKey>?title=<name>&server=<id>`   | A playlist of the account (web only)       |
| `/person/<id>?name=<name>&server=<id>`             | What a member of a cast is in (web only)   |
| `/library?section=<sectionKey>&server=<id>`        | A library                                  |
| `/library/<kind>?server=<id>`                      | The first library of a kind (web only)     |
| `/hub?key=<path>&title=<name>&server=<id>`         | Everything in one row of Home              |
| `/server?tab=history&server=<id>`                  | What goes on on a server (web only)        |
| `/room/<roomId>`, `/r/<roomId>`                    | A Watch Together room                      |

- `<ratingKey>`, `<sectionKey>` and a person's `<id>` are the server's own numbers, so they mean something only together with `server`, the `machineIdentifier` that `/identity` answers with. Each is 1 to 128 of `A-Z a-z 0-9 _ -`. Keep this order of parameters when writing, accept any order when reading, and ignore parameters you do not know.
- Every link an app makes to something on a server names the server. A person's `<id>` is the one in the `filter` of a `Role`, such as `actor=5`. A playlist belongs to one account, so apps do not offer to share its link: nobody else could open it.
- Opening a link selects its server if the account can reach it. If it cannot, say so and name what to do: ask the owner to share the server in Plex, or check that it is on. Never look the number up on another server.
- A link without `server` is an old one: look on the server being browsed, which on the web is the one Home shows. A `server` that is empty or malformed makes the link invalid.
- `/watch/<id>` without `server` is a room in the Android and Apple apps and a title on the web. With `server` it is a title everywhere.
- Rooms name no server: `together.plex.tv` knows it.
