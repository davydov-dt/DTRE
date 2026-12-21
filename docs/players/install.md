# Installing openRTS

## 1. Download the archive

1. Open the project's page: <https://github.openrts.dev>.
2. On the right, find **Releases** and open it.
3. Choose a release:
   - **vX.Y.Z** (for example v0.74.2): a version. Take one if you are not
     sure;
   - **nightly**: the newest build, updated with every change. New things
     come there first, and so do bugs.
4. Under **Assets**, download `openRTS-windows-x64-….zip`.

## 2. Unpack it

Unpack the **whole** archive into any folder, for example
`D:\Games\openRTS`. It may be apart from RTS or inside its folder. Do not
move the programs out of it one by one: they need the files beside them.

The main files:

| File | What it is |
|---|---|
| `openrts_game.exe` | the start menu: start this one |
| `openrts_viewer.exe` | the game itself; the menu starts it |
| `openrts-server.exe` | the server for network play |
| `openrts-updater.exe` | updating without starting the game |
| `openrts-dllhost32.exe` | the helper for RTS locomotive DLLs; it must lie beside the game |

## 3. Install the Visual C++ Redistributable

If Windows says `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll` or `MSVCP140.dll`
is not found, install Microsoft's package:
[vc_redist.x64.exe](https://aka.ms/vs/17/release/vc_redist.x64.exe). It
must be the **x64** one; x86 will not do. If it is installed already,
skip this step.

## 4. First start

1. Start `openrts_game.exe`. The start menu opens.
2. **The RTS folder.** The menu usually finds it by itself. If "Single
   player" shows no routes, open "Settings":
   - in "RTS folder", give the folder with `ROUTES` and `TRAINS` (the
     "Browse..." button opens a folder picker);
   - press "Read";
   - "From the registry" brings back the folder the RTS installer wrote.
3. Go back to "Single player": the routes are listed. Choose a route, a
   consist and a path and press "Start" (more in
   [the start menu](start-menu.md)).

The game opens in its own window while the menu waits. When the game is
closed, the menu comes back. Everything you chose is remembered.

## Settings and the log

openRTS keeps all its own files in `%LOCALAPPDATA%\openRTS` (paste that
into Explorer's address bar):

| File or folder | What it is |
|---|---|
| `viewer_state.ini` | the settings |
| `openrts.log` | the game's log (`openrts.1.log`, `openrts.2.log`: the two runs before) |
| `saves` | saved games |
| `debug_views` | views saved with Ctrl+F6 |
| `RTS_TAPES` | speed recorder tapes |

The menu opens this folder too: "Settings" → "Open the settings and log
folder".

To keep everything beside the program (on a USB stick, say), put an
empty file `portable.txt` next to `openrts_game.exe`.

## Updating

On start the menu asks GitHub whether there is a new version. If there is,
the window "A new version of openRTS" shows what is new in it, with the
buttons:

- **Update**: the archive is downloaded, checked, the game's files are
  replaced and the menu starts again. Settings and saves stay;
- **Release page**: open the release in a browser;
- **Later**: ask at the next start;
- **Skip this version**: do not offer it again.

You cannot update while the game runs. If the game's folder cannot be
written to (in `Program Files`, say), the menu offers to download the
archive by hand or to start the menu as administrator.

An update needs free room: the archive goes into the settings folder
(`%LOCALAPPDATA%\openRTS\update`, usually on drive C:), its files
(about twice the archive) beside the game's. Before downloading, the menu
checks it; if there is not enough, it says how much it needs on which
drive and how much is free ("N MB needed on drive C:, M MB free"). If a
file still cannot be written, the message names the file and why ("no
room left on drive C:", else Windows' reason).

The check can be switched off or run by hand: "Settings" → "Updates". To
update openRTS without opening the game (on a server's computer, say),
use `openrts-updater.exe` beside the menu: a window with the version, the
list of changes and an "Update" button.

Next: [the start menu](start-menu.md).
