# What openRTS is

openRTS is a free, open-source railway simulator. It runs the routes and
trains of RTrainSim (RTS): Kuban, Uspensk, Pavlovsk, the ЭД4М, ЭД9М, ЧС2,
ВЛ10, 2ТЭ10 and others. It is a separate program written from scratch,
not an add-on to RTS.

openRTS has no routes or trains of its own. It takes them from your RTS
installation and changes nothing in it. So you need RTS first
([getting RTS](get-rts.md)), then openRTS ([installing](install.md)).

## What it has

- **Driving from a 3D cab.** The RTS locomotives' DLLs work as they are:
  the КЛУБ, САУТ, САВПЭ, the gauges and the lamps. A train without a DLL
  can be driven from the keyboard.
- **Signals, switches, scenarios.** Signals work by the route's scripts,
  as in RTS. RTS scenarios run with their traffic trains. The track map
  (Track control) shows the switches, signals and trains.
- **openRTS's brakes.** The air runs along the brake pipe from car to car;
  the valves and gauges behave as real ones. If you want it as before,
  the settings have an "As in RTS" set.
- **On foot.** Get up from the chair, walk through the cab, step down to
  the ground, close an end cock or put a chock under a wheel.
- **Network play.** openRTS has its own server: a dispatcher, chat and
  voice on the radio. It can also join an RTS server together with
  `rts1.exe` players.
- **Weather and time.** Thunderstorms with lightning, weather that changes
  by itself, a faster time of day.
- **Graphics.** The picture is as in RTS by default. If you like, the new
  renderer: shadows, lamp light, ray tracing, DLSS.
- **Mods.** Your own textures, sounds and trains on top of the
  installation, without touching its files.

## What the computer needs

- Windows 10 or 11, 64-bit.
- A video card with Vulkan or DirectX 12 and a recent driver. Old cards
  have OpenGL.
- Microsoft Visual C++ Redistributable x64 (see [installing](install.md)).
- An RTS installation with routes and trains.

## Where to start

1. [Getting RTS](get-rts.md): a build with routes and trains.
2. [Installing openRTS](install.md): download, unpack, first start.
3. [The start menu](start-menu.md): the route, the train, the time, the
   settings.
4. [In the game](in-game.md): the Esc menu, saves, the track map.
5. [Controls](controls.md): the keys and how they differ from RTS.
6. [How openRTS differs from RTS](differences.md) in play.
7. [Network play](network.md) and [your own server](own-server.md).
8. [For dispatchers](dispatchers.md): the dispatcher's console and the
   АРМ trainer.
9. [Problems and questions](problems.md): the log, FPS, what to send.

The game's big systems without technical detail are in
[In plain words](../plain/index.md).

## Where to ask

- Discord: <https://discord.openrts.dev>: questions, talk, bug reports.
  The community speaks Russian.
- GitHub: <https://github.openrts.dev>: releases to download and the
  source code.

openRTS is still being developed. New versions come out often, and the
start menu offers to update by itself. The program is under the GNU GPL
v3: you may download it, run it and pass it on freely.

The game's interface is in Russian by default; English is chosen in the
start menu, "Settings" → "Язык / Language".
