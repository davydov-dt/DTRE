# Getting RTS

openRTS plays the routes and trains of RTS but does not contain them. You
need an RTS installation with content. Usually it is a **build**: RTS
itself together with routes, rolling stock and sounds, packed as one
archive or installer.

## Finding a build

Search the web for, say, "RTS сборка скачать" or "RTrainSim build" and
download a build you like. Builds are published by, for example:

- **MDD**;
- **RTSMP**;
- **TCH-KLUB**.

Install the build as its author says, and check once that it starts. The
RTS program itself is also published by its author on his site:
<https://bobstar.online/RTS/download.php>.

openRTS works with any build that has the folders below. Each build has
its own routes and trains, so those are what you will see in openRTS.

## What must be in the folder

The installation folder (the one openRTS asks for) is the one where these
lie side by side:

| Folder | What is in it |
|---|---|
| `ROUTES` | the routes |
| `TRAINS` | the trains: `TRAINSET` (cars and locomotives), `CONSISTS_RTS` or `CONSISTS` (consists) |
| `GLOBAL` | shared models and textures |
| `SOUND` | shared sounds |

The program `rts1.exe` lies deeper, in the `RTS` subfolder. openRTS needs
the folder one level up, the one with `ROUTES` and `TRAINS`.

An example: if `rts1.exe` is `D:\Games\RTS\RTS\rts1.exe`, the
installation folder is `D:\Games\RTS`.

## What openRTS does with the installation

- **It does not change RTS's files.** You can play RTS and openRTS in
  turn with the same installation.
- **It finds it by itself** when the build's installer wrote its path into
  the Windows registry (the RTS installer does), or when openRTS is
  unpacked inside the installation folder. Otherwise you give the path once
  in the settings ([installing](install.md)).
- **It keeps its own files apart:** settings, the log and saves are in
  your user folder, `%LOCALAPPDATA%\openRTS`.

## Rights

RTS is the work of V. Skvortsov; the rights to RTS belong to its owner.
Routes and trains belong to their authors. openRTS is not connected with
them, does not contain their files and does not distribute them: each
player takes the content from their own installation.

Next: [installing openRTS](install.md).
