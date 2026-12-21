# Limits

## The sandbox

- Only Luau's safe libraries: `math`, `string`, `table`, `bit32`, `utf8`,
  `buffer`, `vector`, `coroutine`, `debug.info` and `traceback`, and of
  `os` only the time. No `io`, no files, no processes.
- The libraries' globals are frozen; the script's globals are in a table
  of its own. There are no `getfenv` and `setfenv`: a mod reaches no other
  code's environment.
- Files only through [storage](storage.md), the network only through
  [net](net.md)'s events. No HTTP.

A misbehaving mod holds up neither the server's tick, the frame nor the
other mods: an endless loop (in `pcall`, a coroutine, a `table.sort`
comparison, a string pattern…) is stopped at the call's limit, the mod is
paused, and everything else goes on.

## The limits

Every mod has limits on time, memory, commands, the network, storage and
graphics. The "Scripts" window shows its time, memory, timers, handlers
and errors against them.

A script's work is held to three budgets:

- **Operations**: the safe points Luau passes in your code (a call, a
  return, a loop's round), counted, not timed. The count is the same on
  any computer, so only it decides what the game does: a call stopped,
  work left for the next tick, a step skipped. A tight empty loop passes
  some 400 million a second on a 2024 desktop; ordinary code tens of
  millions.
- **The processor's time** in your code: the load you put on the
  computer. A warning, then a pause. It guards the game; it is not part
  of a normal run. On Windows it is an estimate (the thread's cycles
  divided by a measured rate), good to a few percent.
- **Real time**: a watchdog for one call that hangs.

| Limit | Value | On going over |
|---|---|---|
| one call | 10 million operations | the call stops with an error; the mod is paused until the player or the admin resumes it |
| a mod's main file | 50 million operations | the mod is not loaded |
| one call that hangs | 5 s of real time (a train plugin: 2 s) | the call stops; the mod is paused, the plugin stopped |
| a mod's processor time a tick on the server | 2 ms on average over 5 s | a warning, then the mod is paused |
| a mod's operations in one tick | 500 000 | the rest of its timers and `Tick`s wait for the next tick |
| a client mod's processor time a frame | 1 ms on average | its `Tick`s, timers and `time.Frame` run every other frame; still over: paused |
| a car's components' or a train plugin's operations | 10 000 a car (a plugin's step) on average | it skips that step; the train goes on |
| a train plugin's processor time | 0.2 ms a step on average; 5 ms | a warning in its journal; far over it the plugin stops |
| memory, a mod's state on each side | 64 MB | an error in the call that asked for more |
| timers, event handlers | 4096 each | an error in the call that made one more |
| journal lines | 50 a second, 200 at once | not written; one line tells how many |
| commands | 256 a tick | refused as `"limit"` |
| on one thing in a tick | one: the later replaces the earlier | |
| queued segments | 64 | refused as `"limit"` |
| world objects | 10 000 | refused as `"limit"` |
| `Component:Emit` | 256 a tick, 16 values each | an error |
| `net` events | 16 KB and 20 a second from a player by default, 64 KB at most | dropped before the handler |
| sending to one player | 64 KB a second (all mods) | waits, 4 MB at most |
| world objects to one player | 512 KB a second (all mods) | the rest go in the next ticks |
| `storage.Server` | 16 MB a file, 256 MB a mod | the write is refused |
| `storage.Save`, `storage.Player` | 4 MB, 1 MB | the write is refused |
| lights | 64 | an error |
| sounds at once | 32 | the oldest stops |
| documents, screens | 16, 8 | an error |
| debug lines and labels | 4096 a frame | not drawn |
| keys | 32 | an error |
| a document's image | 4096 × 4096 | not drawn bigger |
| a document or a model member | 256 KB | an error |
| render targets | 8, 2048 px each way | an error |
| post effects | 4 a mod; shaders: 16 files a mod, 16 passes a frame | an error |
| forms open, a mod | 256 | an error |
| forms open, a player | 32; a reply 64 fields of 4 KB, 20 a second | `ShowTo` gives nil and why; a reply over them is dropped |
| a train plugin's VM | 8 MB, a call 1 million operations, its start 50 million | the plugin stops; the keyboard drives the car |
| a train plugin's messages, lines, sounds | 5 messages a second, 50 lines a second, 64 sounds a step | not sent |
| a brake distributor's script, one `step` | 20 000 operations (its file 1 million); watchdog 2 s | the script stops; the car goes on with its built-in distributor |
| a train display's script, one `Draw` or `Event` | 200 000 operations (its file 1 million); watchdog 0.25 s | the script stops; the journal tells why |
| a track formula | 1 million operations a value, 50 million a stretch; watchdog 2 s and 10 s | the field shows the error; the last good geometry stays |

**A server's mods at a player** get half of each graphics limit: 8
documents, 4 screens, 16 sounds, 2048 debug shapes, 16 keys, 32 lights, 4
render targets, 32 colour slots, 512 model nodes.
