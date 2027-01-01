# Your own server

openRTS's server is the program `openrts-server.exe` beside the game. Both
openRTS players and RTS players (`rts1.exe`) join it. Whoever starts the
server is also the dispatcher by default: the server has its own window
with a console on the route's map.

## Starting it from the menu

1. In the start menu: "Network game" → on the right "Own server" → "Open
   the server's start window".
2. In the start window choose:
   - the RTS folder and the route;
   - the season, the weather and the time;
   - **the port**: usually 800, as in RTS;
   - whether to let new players in and how many places there are (0: no
     limit);
   - **the dispatcher password**, if the dispatcher will sit at another
     computer;
   - "Join from Discord", if friends should join through their Discord
     profile.
3. Press "Start". The route loads in seconds, and the window becomes the
   dispatcher's console on the route's map.
4. To play yourself on the same computer, go back to the start menu and
   press "Join my server".

The start window remembers everything till next time. Closing the
server's window stops the server.

## How players reach you

- **On one network** (at home, in a club): players type your computer's
  local address, for example `192.168.1.10`.
- **Over the internet:** open (forward) the server's port on your router.
  **TCP 800** is needed; open **UDP 800** too if you switch on "Positions
  over UDP (experimental)" in the server's window: the voice goes by it
  too. Give the players your external address or name.
- **Without touching the router:** everyone plays in one virtual network
  (Radmin VPN, ZeroTier and the like) and joins by its address.

With another port, players add it after a colon: `address:port`.

## The dispatcher

- **On the server's computer** the console is the server's window itself.
  You can also join from the game: "Join as: Dispatcher (console)"; no
  password is needed.
- **From another computer** the dispatcher joins in "Network game" as
  "Dispatcher (console)" with the dispatcher password. Without a password
  in the start window, nobody can join as dispatcher from another
  computer.

What the dispatcher does: [for dispatchers](dispatchers.md).

## What else the server's window does

- **Trains:** put a consist on the track (first its outline shows; it can
  be shifted and turned round), give a train to a player or take it back,
  delete it.
- **Station routes** for trains, switches, signals.
- **Time and weather** for everyone: the time, its speed, the season, the
  weather, the dynamic weather.
- **Players:** who is in, a message to one or to all, disconnecting a
  player.
- **Tapes:** the drivers' speed recorder tapes, checked by the server, with
  the violations found; "Show the tape" opens the chosen one. Only you see
  them here: the dispatchers do not.
- **The log** of the server and a line for commands (`help` lists them).

## Trains are not lost

The server saves every train on the track as the situation `autosave`
by itself (every 2 minutes by default, and when it stops). At the next
start the previous one is kept as `autosave-previous` and can be put back.

## Updating the server

Players and the server must be the same version. To update openRTS on the
server's computer without starting the game, use `openrts-updater.exe`
beside the menu (a window; no video card needed). Then start the server
again.

## The log

The server writes a log from the first line to the last and, if it
crashes, a crash report. They are in openRTS's user folder
(`%LOCALAPPDATA%\openRTS`), in `server_logs`. If the server crashed, send
that log to Discord.

For starting the server from the command line or without a window, every
option is in the technical documentation:
[openRTS's server](../server.md).
