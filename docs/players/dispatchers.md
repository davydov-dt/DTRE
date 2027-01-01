# For dispatchers

In an openRTS network game the dispatcher gives players their trains,
sets routes through stations, throws switches and clears signals. Today
this is done on the **dispatcher's console** of the openRTS server.
Beside it grows the **АРМ ДСП / ДНЦ**: a workstation like the real one,
with a trainer.

## The dispatcher's console on the server

The console is the route's track map from above and a window with tabs.
It opens three ways:

- **The server's window.** Whoever started the server sees the console in
  its window at once ([your own server](own-server.md)).
- **From the game on the server's computer.** Start menu → "Network game"
  → "Join as: Dispatcher (console)" → "Connect". No password is needed.
- **From another computer.** The same, with the **dispatcher password**.
  The server's owner sets it in the start window. Without a password
  nobody can join as dispatcher from another computer.

What the dispatcher does at the console:

- **Puts trains on the track:** a right click on a track → put a consist.
  First the consist's outline shows where it will stand and where its
  first car faces. It can be shifted and turned round.
- **Gives a train to a player** and takes it back, deletes trains, gives a
  train its number and name.
- **Sees where a train's cars go** to be loaded or unloaded and sends
  them elsewhere: in the server's own window, the "Trains" tab; a ДСП or
  ДНЦ in the АРМ, the "Линия" window.
- **Sets a route:** "Set a route" in the train's menu, the route's end by a
  right click on a track; the order is a train route, a shunting route or
  on the calling-on signal. The way is drawn on the map at once, and
  nothing changes until you confirm it. Then the switches are thrown and
  held until the tail passes, and the signals clear ahead of the train.
  An order on the calling-on signal is refused past a train signal that
  has no lunar-white lens ("signal ЧД has no invitation light").
- **Station routes** from a list, like "Build a route" in the RTS server:
  the routes the train can take next, and a queue. A route set already
  (from the АРМ or by another dispatcher) is in blue: a click gives it to
  the train, and the list goes on from its end.
- **Switches and signals:** throw a switch, lock it from the players, set
  a signal's aspect.
- **Time and weather** for everyone.
- **Talk:** chat, voice on the radio, calls. An approach bell tells of a
  train coming to the station.
- **A radio zone:** on the track map, right click → "Radio zone" → a
  circle round the point, or a rectangle there (its length along the
  track there; set its length and width above). Players outside all your
  circles and rectangles do not hear you, nor you them. To change one:
  right click inside it → "Edit…", then drag it: inside to move it, a
  circle's edge for its radius, a rectangle's end or side for its length
  or width, its round handle to turn it. Up to 16 shapes in all. Other
  dispatchers are not heard by default ("Hear the other dispatchers").
  An older server takes a rectangle as a few circles round it (the menu
  says so).
- **The station channel:** shunting has a radio channel of its own. You
  hear both; the "Channel: …" button beside "On the radio" (or Shift+Delete)
  chooses the one you talk on. Each has a switch and a volume in "Voice
  settings". Its zone is drawn apart: right click → "Station radio zone"
  (blue on the map); not drawn, it is as the train radio's.

## The АРМ ДСП / ДНЦ and the trainer

The АРМ is the workstation of a station's duty officer (ДСП) and of the
train dispatcher (ДНЦ), as on a real railway: the station's or the line's
diagram, routes, a log, a queue, the train graph (ГИД) and the selector
phone. It is a separate program, `openrts-arm.exe`; it needs neither the
game nor a server, only a video card with OpenGL 3.

**The trainer.** Start `openrts-arm.exe` without options. You are on a
training line: the ДСП's console of Берёзово station or the ДНЦ's console
of the Сосновка — Кедровая section (4 stations; trains run by
themselves on the signals).

- A route is set by clicking its start and end (or by a directive); a
  refusal is written in the log, and the strip above the diagram shows
  what is in the way.
- Small white dots «В1», «В2»… by the tracks are the buttons of another
  way to the same end: press one between the start and the end.
- Blue strokes along a track: no overhead wire there, an electric engine
  cannot go.
- On a stretch with a semi-automatic block (ПАБ) a train leaves by the
  neighbouring station's consent: «Запрос согласия» asks for it, the
  neighbour presses «Дача согласия». When the train is in, the receiving
  station presses «Дача прибытия»: no other train goes before that. The exit
  signal closed again and no train gone: «Искусственное прибытие» at the
  receiving station.
- Responsible commands (such as releasing a route by hand) have their own
  window, with a reason and a counter, as on a real console.
- The "Тренажёр" (trainer) window: pause, speed from ×1 to ×10, faults
  (false occupancy, a switch losing control, a trailed switch, a burnt
  lamp, a lost link), the rules "Игровые" (game) or "Профессиональные"
  (professional).
- "Сохранить запись" (save a recording): a recording of the shift that
  replays to exactly the same. Found a bug? Send the recording to Discord:
  it lets the bug be repeated.

**Over the network.** In the АРМ: "Файл" → "Подключиться к серверу…"
(the address, a name, the dispatcher password). Then several people work
on one line: one ДСП per station, one ДНЦ per section. The server is
started with a training line for that (the option `--signalling-line`);
players' trains do not run on it yet. A dispatcher who joined such a
server from the game opens the same workstation with the "АРМ ДСП / ДНЦ:
открыть окно" button in the "Централизация (АРМ ДСП / ДНЦ)" window.

**Why is it red?** Choose the signal: its card has "Почему так?" with the
answer in a phrase ("Закрыт: секция 9СП занята (поезд 2001)"). Click the
phrase and all the conditions unfold: the route, the switches, the sections,
the stretch, the level crossings, the next signal and the rule the lights were
chosen by. Green ones are met, red ones are what it is closed by. Click a
condition and its section, switch or route is marked on the diagram. The ДНЦ
chooses a stretch's track: its block signals are listed in the card, each with
its answer.

**A signal shows a wrong light.** Choose it and press "Сообщить об ошибке
СЦБ…". The server keeps a case: that signal and the last five minutes of the
line. "Файл" → "Ошибки СЦБ: случаи…" lists them and opens one: every event,
back and forward by a tenth of a second. The file can be sent to Discord: it
has no names in it.

The АРМ speaks Russian only, like the real ones.

**Where to get it.** From the release after v0.74.2 on,
`openrts-arm.exe` lies in the openRTS folder, beside the game. Before
that, the trainer comes as trial builds in
[Discord](https://discord.openrts.dev).

**Not there yet.** openRTS's own signals and interlocking on RTS routes,
real stations' diagrams in the АРМ, players' trains on the АРМ's line,
orders to drivers, voice on the selector (the other end in the trainer is
a bot). How it is meant to be: [In plain words: signals and the
АРМ](../plain/signals.md).

Technical details: [openRTS's server](../server.md),
[native signalling](../native-signalling.md),
[the trainer's recordings](../signalling-recordings.md).
