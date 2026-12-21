# Scripting API

openRTS's script mods are written in **Luau**, a typed language derived
from Lua 5.1. A mod can see the world, the trains, the track and the
players, change them through checked commands, open its own windows, draw,
play sounds, bind keys, put objects into the world and give cars its own
components and logic.

This section is the modder's reference: what each module gives, on which
side it works and what is ready. The design and the reasons behind it are
in the technical documents [Mods and their API](../mods-api.md) and
[Scripting](../scripting.md). The types of every member are in the file
`sdk/mods/openrts.d.luau` of the repository: give it to your editor's
Luau language server and it completes and checks your code.

## Status

The script mods' stages 1–5 and part of stage 6 were built on 2026-12-18.
They come with the release after v0.74.2. On these pages:

- **built** means it works in that version;
- *planned* means it is designed but not there yet: calling it is an error
  or it does nothing, as the page says;
- the design reference marks some forms *proposed*: they work as
  described, and a later API version may change them by the rules of
  [versions](types.md#versions).

The API version is **1.0** (`util.ApiVersion`).

## Where to start

1. [Your first mod](first-mod.md): a mod in ten lines, step by step.
2. [A mod's files](mod-files.md): the folder, `mod.json5`, permissions,
   settings, `require`, texts.
3. [A mod's life](lifecycle.md): the two sides, the tick, commands,
   reloading, errors.
4. Then the modules you need, the [types](types.md), the
   [limits](limits.md) and the [examples](examples.md).

## The modules

| Page | What | Side |
|---|---|---|
| [Globals](globals.md) | `MOD`, `SERVER`, `CLIENT`, `IsValid`, `tr`, `trf`, `print`, `require`, `component`, `COMPONENT` | both |
| [util](util.md) | timers, the log, live values, JSON5, units | both |
| [time](time.md) | the game's clock, its pace, the pause, the tick and the frame | both |
| [Events, commands, timers](events-commands.md) | `Event`, `Connection`, `Command`, `Timer` | both |
| [Vector and Location](vector-location.md) | positions in the route's metres, tiles | both |
| [world](world.md) | the route, objects, the ground, rays, the weather | both |
| [components](components.md) | components of objects and cars, a mod's own components | both |
| [trains](trains.md) | trains, cars, owners, crew, control rights | both |
| [track](track.md) | switches, signals, station routes, platforms: the dispatcher's work | both |
| [players](players.md) | the players in the session | server; the client's own player |
| [net](net.md) | messages between a mod's server and client parts | both |
| [storage](storage.md) | the mod's data: in the saved game, on the server, in the player's settings | both |
| [ui](ui.md) | windows, panels, forms, screens on cars (RmlUi), the canvas | client; forms from the server |
| [render](render.md) | lights, debug lines, colours, post effects, images drawn by code | client |
| [Shaders](shaders.md) | a mod's own WGSL pass over the picture | client |
| [sound](sound.md) | sounds on cars, at points, in 2D | client |
| [input](input.md) | the mod's keys, what is under the mouse | client |
| [Train plugins](train-plugins.md) | a locomotive's logic in Luau: `Cab`, `Engine`, `Loco` | where the train is computed |
| [Display scripts](display-scripts.md) | the scripts of cab displays: `surface`, `CurTime` | client |

## Who this is for

For anyone who wants to make a mod: a dispatcher's automation, a station
board, a level crossing that closes before a train, a train's logic, an
effect on the picture. No C++ and no build of openRTS is needed: a mod is a
folder of text files.

Content mods (textures, sounds, models without scripts) need no code at
all: see [In plain words: mods](../plain/mods.md).
