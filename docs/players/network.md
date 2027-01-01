# Network play

In a network game several players drive on one route, and a dispatcher
gives them trains and sets their routes. You can join an openRTS server or
an RTS server (`rts_server.exe`).

![The "Network game" tab: the server address, the nick, "Join as", "Start at", "Without a train"](../images/players/start-menu-network-en.png)

## Joining

1. In the start menu, open "Network game".
2. **Server address**: the one who started the server gives it, for
   example `game.example.com` or `192.168.1.10:800`. Without a port, 800
   is taken.
3. **Nick**: how the other players and the dispatcher see you, 1 to 15
   characters.
4. **Join as**: "Driver" or "Dispatcher (console)" (about the console:
   [for dispatchers](dispatchers.md)).
5. **Start at**: "In the cab" (when the dispatcher assigns your train, you
   sit at its desk) or "Above the train" (the camera follows it from
   above).
6. **Without a train**: the box "Go in without a train (to look round, to
   help a driver)" puts you into the world at once; the dispatcher may
   give you a train later, or a driver may take you as his helper.
7. Press "Connect".

The server sets the route, the time, the season and the weather. The
route must be in your RTS installation too: the game opens it from there.
Until the dispatcher assigns a train, the game waits and the menu says
so. The wait can be cancelled.

The servers you have joined are listed under "Servers joined before": a
click puts the address in.

**The project's server** is `game.openrts.dev` (port 800). If the name
does not work (the game cannot find or reach it), try its address
instead: `91.231.182.3:800`. It is the same server.

## In the game

- **Chat:** Tab, the text, Enter sends it to everyone; `/л <nick> <text>`
  to one player.
- **Voice on the radio:** hold the forward side mouse button. Another key
  can be chosen in the chat's "Voice settings". A dispatcher may have his
  own radio zone: whoever is outside it, he does not hear.
- **Two radio channels:** the train one, everyone's at first, heard within
  10 km, and the station one, for shunting, within 4 km. The "Channel: …"
  button in the chat's window or Shift+Delete switches; you talk, call and
  hear on the one chosen ("Voice settings" → "Hear both radio channels"). On
  a server of v0.81.0 or older there is the train channel alone.
- **Aloud:** hold the right Ctrl: heard only by those nearby, within 50 m.
- **A radio call:** Delete: those who would hear you get a tone and see
  "Calling: …" on their screens.
- **Your train is saved:** Esc → "Saves". When you join next time, you
  are offered it back.
- **The tape for decoding:** the speed recorder's tape is kept by itself. At
  the trip's end press "Send for decoding" in the window that opens (or
  Esc → "Exit" on the way): the server checks the tape and shows you what
  it found; its owner sees it too.
- **A signal shows a wrong light:** press «Ошибка СЦБ…» on the F4 card, or
  right-click the signal on the map. Say in a line what is wrong: the server
  keeps the last five minutes, and it can be looked into. Only where the
  server runs openRTS's interlocking.
- In a network game the server sets the time, its speed and the weather:
  your own environment settings are then greyed out.

## The server runs the trains

On an openRTS server the server computes the players' trains, and a
player is the driver at the controls. The server also couples and
uncouples: drive up to another train, stop by it, and the server couples
the trains for everyone at once. If the server refuses, the reason is on
the screen.

So **the game and the server must be the same version**: after updating
openRTS, update the server too.

## Joining through Discord

If the server allows "Join from Discord", your Discord profile shows
"Join". A friend presses it, and his openRTS start menu opens and joins
the same server. Showing the game in the Discord profile is switched on
in the start menu's "Settings".

## An RTS server

openRTS joins an RTS server (`rts_server.exe`) the same way: the address,
the nick, "Connect". openRTS and `rts1.exe` players play there together.
What RTS does not have (voice, trains run by the server and more) works
only on an openRTS server.

## When it does not connect

- Check the address and the port. Ask the server's owner whether the port
  is open.
- The project's server by its name `game.openrts.dev` does not answer:
  try its address `91.231.182.3:800`.
- "The server takes no new players: all its places are taken, or it lets
  nobody new in."
- "The server speaks another protocol version": update openRTS (or ask
  for the server to be updated).
- More in [problems and questions](problems.md).

Your own server: [your own server](own-server.md).
