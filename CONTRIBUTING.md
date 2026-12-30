# Contributing to Multiplex

Thank you for looking. The most useful things right now:

- **Try it and say what went wrong.** [Open an issue](https://github.com/AugusDogus/multiplex/issues/new/choose). What is known to be missing is under [Not there yet](docs/status.md#not-there-yet), and on the pages it links to.
- **Run a console app on a real console.** Version 1 ran on a GameCube, and version 2 is waiting for its first. [How](apps/consoles/README.md).
- **Fix a bug.** For something larger, open an issue first, so that nobody works for nothing.

Security problems go to [a private report](SECURITY.md), not to an issue.

## Set up

You need [Bun](https://bun.sh) 1.4 or newer.

```sh
git clone https://github.com/AugusDogus/multiplex.git
cd multiplex
bun install
bun run emulate                    # a stand-in for Plex with made-up titles
bun --filter @multiplex/web dev    # in a second terminal
```

Open <http://localhost:5173/?emulator=http://127.0.0.1:32401>. You need no Plex account for this, and the tests never use one.

The other apps need their own tools. Each has a page: [desktop](apps/desktop), [Android](apps/android/README.md), [Apple](apps/apple/README.md), [consoles](apps/consoles/README.md). [AGENTS.md](AGENTS.md) has the layout of the repository, all commands and the rules for code. They hold for people too.

## Checks

CI runs these on every pull request. Run the ones for what you changed:

| You changed         | Run                                                                                                        |
| ------------------- | ---------------------------------------------------------------------------------------------------------- |
| Anything            | `bun run check`                                                                                            |
| TypeScript          | `bun run knip` and `bun run test`                                                                          |
| Rust or the desktop | `cargo fmt --all -- --check`, `cargo clippy --workspace --all-targets -- -D warnings`, `bun run test:rust` |
| Android             | `cd apps/android && ./gradlew :core:test :app:testDebugUnitTest :app:assembleDebug`                        |
| Apple               | `cd apps/apple && swift test`, and on a Mac the Xcode builds on [its page](apps/apple/README.md)           |
| Consoles            | `bun run test:c` and `make -C apps/consoles/host-sim run test`                                             |

Without Swift, its tests run in a container: `podman run --rm -v "$PWD":/w -w /w/apps/apple swift:6.2 swift test`.

A rule for keeping a room in sync exists in five languages. If you change one, change all five, and add the rule and a case that all five run, as [the shared cases](spec/conformance/README.md) explain.

## A good pull request here

- **It does one thing**, and changes no more than that needs.
- **It starts with the problem**, in plain words: what a person saw, and what they see now.
- **It has a `## Verification` section**: what you ran and what you saw. Also say what you did not try, for example a real Plex server or a real device. That is no reason to reject it. Leaving it out is.
- **It brings a test** that fails without the change, where that is possible.
- **It has pictures** if it changes what people see. Use the made-up library, never your own.
- **It holds nothing private**: no Plex token, server address or library.
- If people will notice the change, add a line under "Unreleased" in [CHANGELOG.md](CHANGELOG.md).

Commits follow [Conventional Commits](https://www.conventionalcommits.org), for example `fix(web): keep the place in a film after a reload`. Rebase on `main`, do not merge it into your branch.

## Pull requests written with AI

They are welcome, and most of this project was [written that way](docs/status.md#how-ai-was-used). The same rules hold for all of them:

- **You understand the change** and can answer questions about it yourself.
- **You have run it**, and the Verification section says what you saw, not what should happen.
- **The last line names the tool**: `Created with <model> in <tool>.` Commits carry no such line, so the pull request is the only place that shows it.

A pull request that nobody has run, or whose author cannot explain it, is closed.

## License

What you contribute is under the [MIT license](LICENSE.md), like the rest.
