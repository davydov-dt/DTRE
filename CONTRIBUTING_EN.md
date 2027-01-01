# Contributing to openRTS

[Русская версия](CONTRIBUTING.md)

Thanks for helping. Below are the rules that let a change be checked and
accepted.

## Before you start

- Questions, ideas and bugs go to [Discord](https://discord.openrts.dev).
  For a bug, say what you did, what you expected and what happened, and
  attach `openrts.log`. It is in `%LOCALAPPDATA%\openRTS`, next to
  `openrts.1.log` and `openrts.2.log` from the two runs before.
- Discuss a large change (a new system, a rework of an existing one, a new
  file format) in Discord first. The architecture is changing, and work on
  the structure that is going away may be lost. What is changing is
  described in:
  - [car and train architecture](docs/car-architecture.md);
  - [mods and their API](docs/scripting.md);
  - [map editor](docs/editor.md);
  - [roadmap](docs/roadmap.md).
- What goes into openRTS is the project author's decision.

## Pull requests

1. **One change per pull request:** one feature or one fix. Send unrelated
   things as separate pull requests.
2. **A branch of your own off the current `master`.** Not your fork's
   `master` and not its release branch. Whole fork branches (with their own
   versions, merges and unrelated changes) are not accepted.

   ```sh
   git fetch upstream
   git switch -c my-change upstream/master
   # a commit already made on another branch is brought over with:
   git cherry-pick <commit>
   ```

3. **Conflicts with `master` are resolved by the pull request's author:**
   `git rebase upstream/master` or a merge of `master` into your branch.
4. **Description:** what the player notices, how to test it, what could
   break. If the picture changes, add screenshots before and after.
5. **The build and all tests pass.** CI builds every pull request.
6. **Leave `CHANGELOG.md` and the version number alone:** they are written
   at release.

Unfinished work can be opened as a draft, to discuss it early.

## Building and tests

How to build: the "Building" section of the [README](README_EN.md). Tests:

```powershell
ctest --test-dir build -C Release --output-on-failure
```

The tests on RTS content run when the RTS installation is given at
configure time: `-DOPENRTS_TEST_ROOT=<RTS folder>`. Without it they are
skipped.

Send new behaviour with a test in `tests/`, if possible without RTS
content, on small data of its own.

## Code

- C++20, in the style of the code around it. Comments explain why.
- Module boundaries:
  - `formats` — reading files;
  - `assets` — finding and loading;
  - `simulation` — state and physics without a window;
  - `renderer` — the video card;
  - `viewer` — the window, input and calling the rest.

  WebGPU must not reach `formats`, `assets` or `simulation`. Logic the
  server runs lives in `simulation`, not in `viewer`.
- RTS behaviour is restored from its documentation, its content files and
  watching the game. Findings are written up in `docs/reverse/` in your own
  words, with a confidence level: CONFIRMED / PROBABLE / UNKNOWN.

## Interface and log text

- The interface is Russian by default. Every interface and log string goes
  through `tr()` / `trf()`, and its Russian translation is in
  `ui/src/text*.cpp`. The test `openrts.ui_text` checks the sources. The
  `printf` conversions match in the English and Russian text.
- A control's meaning goes in its label or state, not only in a tooltip.
- Text does not run past the edge of a window or column: it wraps or
  scrolls.

## Documentation

Documents in `docs/` are written in English, their Russian copies are in
`docs/ru/`. Change one, change the other. Describe new behaviour next to
the description of the behaviour around it.

The pages for players (`docs/ru/players/`, `docs/ru/plain/`) are written
in Russian first, their English copies go in `docs/players/`,
`docs/plain/`. A new member of the mods' API in `sdk/mods/openrts.d.luau`
is described in `docs/api/` and `docs/ru/api/`: the site's build warns
about the ones missing.

## Where code and data come from

- **Your own code.** Open Rails and other simulators serve as a reference
  for formats and behaviour; no code is brought over from them.
- **Not accepted:** code from leaks, from decompiling other people's
  programs and from closed projects.
- **Third-party libraries:** only under a licence compatible with GPL v3,
  and after discussion.
- **Content of RTS, MSTS and other games** (models, textures, sounds,
  routes, DLLs) does not go into the repository: tests read it from the
  installed game.
- **No personal data**, passwords or keys. Do not write other people's
  names or nicknames in commits and documents: write "testers", "players".

## Licence

openRTS is distributed under the [GNU GPL v3](LICENSE) with the additional
permissions in [LICENSE-EXCEPTIONS.md](LICENSE-EXCEPTIONS.md). By sending a
pull request you agree that your contribution is distributed on the same
terms, those permissions included.

Every source file (`.c`, `.cpp`, `.h`, `.hpp`, `.wgsl`) begins with a
header: the repository's address, the copyright, the licence. Begin a new
file with the same three lines as the ones beside it: the test
`openrts.source_headers` names the files without them. Do not take other
people's headers away. [AUTHORS](AUTHORS) lists those whose code is in the
project; to be there under another name, or not at all, say so in the pull
request.

## Forks

The GPL allows forks. Under GPL v3 (section 5a) a modified version must be
clearly marked as modified. Name and describe an unofficial fork as a
project of its own, and do not present its releases as openRTS releases.
Advertising forks and other projects in openRTS's channels needs the
administration's consent.
