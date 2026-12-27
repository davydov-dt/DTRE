# Mods

openRTS has two kinds of mods. Both lie in the `MODS_OPENRTS` folder at
the root of the RTS installation (beside `ROUTES` and `TRAINS`) and do
not touch RTS's files: remove a mod, and everything is as it was.

## Content mods

These replace and add things: new route textures, a locomotive's sounds,
a new car, a livery. A mod is a folder or a ZIP archive with the same
paths inside as in the installation. For example, a mod with a texture
for Kuban:

```
MODS_OPENRTS/HD_Kuban_Textures/ROUTES/Kuban_RTS/TEXTURES/brick.ace
```

The game sees this texture instead of the original, and the original
itself does not change.

**Switching it on.** Start menu → "Mods": tick the mod. It works from the
game's next start. The same can be done by hand: the menu keeps the list in
the file `openrts.ini` at the installation's root, in the `[Mods]` section
(the rest of the file it leaves as it is):

```ini
[Mods]
1 = HD_Kuban_Textures
2 = VL80k_Sounds.zip
```

The lower the line, the stronger the mod: when two mods change one file,
the lower one wins. In the menu, "Up" and "Down" move a mod.

> The `RTS/MODS` folder is RTS's own plugin folder; it has nothing to do
> with openRTS's mods.

## Script mods (Luau)

A script mod is a mod with a program. It is written in the **Luau**
language and can add new things to the game: its own windows and
captions, objects in the world (say, a barrier that closes before a
train), lights, sounds, keys, automation for the dispatcher, logic of
cars. A script mod is known by the file `mod.json5` in its folder. It is
switched on the same way, in the start menu's "Mods" tab.

Script mods are a new part of openRTS. They come in the release after
v0.74.2.

**Is it safe?** A mod runs in a "sandbox":

- it cannot reach the computer's files, the network or programs: only
  what openRTS allows;
- a mod has limits: the time of one call (200 ms), memory (64 MB), the
  number of commands and timers. A mod that hangs or eats up its memory
  is stopped and paused. The game, the server and the other mods go on.

**The "Scripts (mods)" window.** It opens from the full panel
(Shift+Esc), on the "General" tab. It shows every mod: whether it runs,
how much time and memory it takes, its errors. A mod can be paused,
reloaded, its settings and keys changed.

**The server's mods.** A server can have its own mods. When you join
such a server, their parts for the player download by themselves and run
on your computer. To have the game ask first, switch on "Ask before
downloading the server's mods" in the settings. What was downloaded is
kept and not downloaded again until the mod changes.

## Making your own mod

- A content mod: put the files in `MODS_OPENRTS/<name>/` at the same
  paths as in the installation, and switch it on in the start menu.
- A script mod: start with the [scripting API](../api/index.md): the
  first mod step by step, and examples.

## More

- [The virtual file system](../vfs.md): layers, packs and the mods'
  order.
- [Mods and their API](../mods-api.md): how script mods work.
- [Scripting](../scripting.md).
- [openRTS materials (PBR)](../pbr-materials.md): materials in mods.
