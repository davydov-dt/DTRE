# The АРМ simulator: recordings and snapshots

`openrts-arm` without arguments is a simulator: the consoles of the plan
([native-signalling-implementation.md](native-signalling-implementation.md),
"A program of its own") work with the interlocking library and a simple
train engine in the same process, with no game and no server. This page
is about its files: what a recording and a snapshot hold, why a recording
played again gives the same state, and how a recording becomes a test.

## The time

The model runs on a fixed tick, ten ticks a second of game time. Nothing
in it reads the machine's clock, every number is whole, every delay is
kept as the tick it ends at, and the only randomness (the confirmation
codes of responsible commands) comes from the scenario's seed. The window
only decides how many ticks to run in a frame: pause, ×1, ×2, ×5, ×10, a
step of one tick or of one second (the strip under the menu, the menu
«Тренажёр», the space bar).

## A recording

Every command of a console (a ДСП's, the ДНЦ's) and every action of the
simulator's own window (a fault switched on, a train added, a seat taken,
the link cut) is kept with the tick it was applied in. «Сохранить запись»
(the «Тренажёр» window, «Запись и снимок», or the «Файл» menu) writes them
to `arm-records/recording-<date>-<time>.json5` beside the program:

```json5
{
  format: 3,              // the file's format
  rules: 2,               // the version of the model's rules it was made under
  title: "…",             // what it shows, in words (optional)
  line: "sim-line",       // the line's file
  infra: "64d1e453…",     // the hash of the line's infrastructure
  start: { scenario: { start: 28800, seed: 1, rules: "game", controls: {…}, trains: […] } },
  //     or { snapshot: {…} }: a recording may start from a snapshot
  inputs: [
    { tick: 20, n: 0, time: "08:00:02.0", as: "dsp", user: 1, session: 1,
      cmd: "set_route", start: "Берёзово:Н", to: "Берёзово:IП" },
    { tick: 932, n: 0, time: "08:01:33.2", sim: "switch_control", switch: "Берёзово:4", lost: true },
  ],
  end: { tick: 5077, time: "08:08:27.7", hash: "430a8bca…", state: {…} },
}
```

- The key of an input is its **tick**; `n` is its place among the inputs
  of the same tick, and they are applied in that order. `time` is the
  game clock of that tick, written only to be read by a person.
- Objects are named by their keys (`Берёзово:Н`, `Берёзово:9СП`,
  `Берёзово — Липовая#II`), never by numbers of the program's tables.
- `cmd` is a command of the interlocking (`set_route`, `cancel_route`,
  `invitation`, `release`, `throw`, `block`, `direction`, `consent`,
  `close_track`, `auto_working`, `reopen`, `request_control`, `handover`,
  `accept_control`) with who gave it; `sim` is an action of the
  simulator (`false_occupancy`, `switch_control`, `run_through`,
  `repair_switch`, `lamp_fault`, `link`, `add_train`, `remove_train`,
  `hold_train`, `reverse_train`, `shunting_train`, `dnc`, `bot_request`,
  `set_control`, `rules`, and since format 2 `uncouple` — a train's
  `number`, how many `cars` and from which `side`, +1 the right end on a
  diagram, −1 the left one — `couple`, a train's `number` and `on`, and
  `order`, a train's `number` and how many `cars` it runs on before it
  stands, 0 to call the order off; since 2026-12-25 `compound`, a
  `station` and `on`: the station's setting «Набор маршрута до дальнего
  светофора»). A `set_route` of such a route has `compound: true` and
  `chain`, the keys of its routes in the train's order; a scenario may
  name the stations that start with the setting on, `compound: [...]`.
  All of it is left out where it is not used, so the format's number
  stayed 3; a program older than this refuses such an action with a line.
- `end` is the tick the recording stops at, the hash of the state there
  and the state itself (to show what differs when it does).

**Replay.** The program starts from `start`, applies each input at its
tick in the order of `n` and runs to `end.tick`. The state must then be
the recorded one byte for byte: its hash is compared with `end.hash`. In
the window: «открыть» beside a file in «Сохранённые файлы», or
`openrts-arm --play file.json5`; the recording plays at the speed chosen
(or «Проиграть до конца сразу»), and the banner says whether the end
matched. A command given by hand while it plays makes the end differ, and
the banner says so.

## The hash

The hash is of the **canonical** text of the model's state: JSON5 with
the objects in a fixed order (by their stable keys or numbers), only the
fields that differ from their defaults, no pointers, no order of a hash
table, no time of the machine and nothing of the interface (what is
chosen, which window is open). The same state built in another order of
insertions gives the same text and the same hash (`openrts.signalling`
checks it). The hash is xxh3-128 of that text.

## A snapshot

«Сохранить снимок» writes `snapshot-<date>-<time>.json5`: the format's and
the rules' versions, the line, and the whole state: switches, lockings,
routes, timers, trains, faults, counters of responsible commands, the
bots' timers. Opening it puts the simulator into that state, and a
recording made after that starts from the snapshot (it carries it in
`start`).

The train graph is no part of either: a recording and a snapshot carry
neither what the trains did nor the graph's marks. A recording played
from its start draws its threads again and writes again the two marks
the graph makes by itself (a train held before a closed entry signal, a
running time over its norm); the dispatchers' own words on the graph are
not in it.

## Versions

Both files have two numbers.

- `format` is the file's format. An older format is read through explicit
  migrations, one step per version (`recording_migrations()`,
  `snapshot_migrations()` in `signalling/sim/recording.cpp`). Where a step
  is missing the program says so in one line («файл формата 0: в этой
  программе нет перехода с него на формат 1») and opens nothing; it does
  not crash. A file of a newer format than the program's is refused the
  same way. The formats: 1 — the first; 2 (2026-12-19) — the trains'
  cars and the scenario's tasks: the actions `uncouple`, `couple` and
  `order`, `cars` and `loco` in a train's plan, `tasks` in a scenario,
  and in a snapshot a train's `cars`, `cars_mm`, `ahead`, `loco`,
  `coupling`, `order` and the state's `next_cut` and `tasks` (each with
  the tick it was `done` in). Each of them is left
  out where there are no cars, so a file of format 1 is a file of
  format 2 as it stands: the step 1 → 2 changes nothing in it, the
  program opens it with the note «переведён из формата 1 в формат 2»
  and plays it to the same hash. A program of format 1 (the testers'
  builds before the cars) refuses a file of format 2 with the line
  about a newer program; it does not misread it. 3 (2026-12-19) — trains
  that run by a timetable, under the line's speeds and grades
  (`timetables.md`): in a scenario `dynamics: true` and `profile` (the
  hash of the speeds and grades it ran by); in a train's plan `mass` (t)
  and `power` (kW), and a stop of its `stops` may have `arrive` and
  `depart` (seconds from the scenario's start), `pass: true`,
  `technical: true`, `end: true` (its run ends there); in a snapshot
  `dynamics`, `profile`, a train's `dyn` (its six numbers of the train
  model) and six items for a stop where it has a departure time. All of
  them are left out of a scenario without `dynamics`, so the steps
  1 → 2 → 3 change nothing in an older file and it plays to the same
  hash. A recording made with `dynamics` opens only on a line with the
  same `profile`: on another the program says «запись сделана с другими
  скоростями и уклонами линии» and opens nothing.
- `rules` is the version of the model's rules (`rules_version` in
  `include/openrts/signalling/canonical.hpp`). A file of newer rules than
  the program's is refused with a line. A recording of older rules is
  played, with a note that its end may differ. The versions: 1 — the first
  testers' build; 2 (2026-12-18) — a train makes its timetable's stop on
  the receiving track only (the track a train route of reception ends on,
  the way the train runs), where under rules 1 it stood on the station's
  first section, the one behind the entry signal included; 3 (2026-12-18)
  — a route asked again while its instance waits in the queue is refused,
  where under rules 1 and 2 it was queued a second time (and locked for
  nobody once the train had left by the first); 4 (2026-12-18) — a
  shunting train goes only where a shunting route leads it and never
  past the station's boundary, where under rules 1 to 3 it ran on past a
  lunar white signal until a signal that faced it, out onto the stretch
  when the route's end had none; 5 (2026-12-18) — toward a stretch a
  shunting route ends behind the shunting signal of the throat's boundary
  and is asked for by that signal, where under rules 1 to 4 it was set to
  the section before the entry signal itself, a signal there or not; 6
  (2026-12-18) — a shunting train at the end of its route stands with its
  whole length in the route's last section where it fits there (its tail
  3 m past the joint behind it, its head no nearer than 2 m to the joint
  ahead), where under rules 1 to 5 it always stood 15 m before the joint
  ahead, so that behind a signal with a short section its tail stayed
  before the signal and no route from it could be set. A train longer than
  the section stands 2 m before the joint ahead with its tail in the
  throat; 7 (2026-12-19) — the aspects by РУ-56-2018
  (native-signalling-implementation.md, "The aspects follow РУ-56-2018":
  the lunar white for a departure onto the wrong track, one light on a
  side track's exit signal, the yellow flashing before two yellows, no
  invitation onto the wrong track), and a shunting train whose way ends
  behind a shunting signal facing back stands right behind that signal,
  its tail 3 m past the joint, where under rules 6 it ran on to 15 m
  before the section's far joint; held («Стоять») with its head already
  behind that signal it first pulls on to that place, where before it
  stopped at once across the signal's joint; 8 (2026-12-19) — an exit
  signal's invitation only onto a double-track stretch with an automatic
  block (РУ-56-2018, 9.2; under rules 7: anywhere but onto the wrong
  track; the tests' six recordings end the same); 9 (2026-12-19) — a
  shunting route locks its last section too (the track, the dead end or
  the place behind a shunting signal it leads to) when that section is
  free, and lets it go when the move is in it or the route is cancelled
  (under rules 8 only the throat was locked); 10 (2026-12-19) — it locks
  that section when it is occupied too (under rules 9 an occupied one
  was left unlocked), and a departure route is not locked while the
  first block section past its exit signal is occupied (under rules 9
  it was locked and its signal waited closed; the tests' six recordings
  end the same); 11 (2026-12-19) — a route asked from a console that
  cannot be locked at once is refused under both sets of rules, and the
  queue is left to the server's own routes, a station's automation, auto
  working and «Выезд за входной» (under rules 1 to 10 a console's route
  waited in the queue under the «Игровые» rules). A recording made
  under the «Игровые» rules in which a dispatcher's route stood in the
  queue opens as before, with the note about its rules, and plays to
  another end: where it was queued it is refused now, and what was set
  by itself later is not set. What it did to the tests' recordings is
  below; 12 (2026-12-19) — the trainer's trains have bodies: a train
  stands 10 m before another train or cars standing on its way, and
  told to couple it runs up to cars with no locomotive and takes them
  (under rules 1 to 11 a train ran through whatever stood on its way).
  The interlocking's own rules are those of 11. A recording in which no
  train met another on its way plays to the same end; one in which a
  move was sent onto an occupied track, or a train was received by the
  invitation onto a track with a train on it, ends with that train
  standing before the other one, not inside it; 13 (2026-12-20) — a
  station's automation receives a train coming by the wrong track of a
  stretch (at the entry signal from the wrong track, НД or ЧД) as soon
  as the train is on any block of that track running its way, or its
  departure onto the track is set at the other end, where under rules
  1 to 12 it was received only once it was in the signal's approach,
  its last two blocks; its own departure by auto working onto that
  track, with no train come to it, gives way to such a train, and it
  sets no departure onto a track a train comes in by; 14 (2026-12-20) —
  the automation asks for a stretch's track the other way only for a
  train of its station waiting to depart onto it, where under rules 1
  to 13 it asked a turned track back to its normal way as soon as it was
  free, a train or none; a person's change of the direction stands 5
  minutes or until a train has gone over the track, his refusal of the
  automation's request 5 minutes (under rules 11 to 13 it asked again a
  minute later); on a track both ways run on (a whole line's single
  track) the train that has waited longer goes first once the track is
  free; 15 (2026-12-25) — a shunting move that stands right behind the
  signal facing back runs on for the shunting move coming in after it, as
  far as that one needs to stand behind the signal too, where under rules
  7 to 14 it stayed and the second stood across the signal; and an
  `order` runs a move past that place, to the way's own end, where under
  rules 7 to 14 the order stood and nothing moved. In the interlocking,
  with the same number: a route a train has used, its track taken out of
  it by the artificial release, is no longer hostile to a route onto that
  track from the other end, where under rules 1 to 14 it was while any
  section of it was left locked; 16 (2026-12-25) — the invitation is
  asked only at a signal whose mast has a lunar-white lens (an entry
  signal's own invitation light, the white of an exit or a route signal's
  shunting indication), and is refused at one without it, an additional
  entry signal's yellow, red, yellow, with «на светофоре … нет
  пригласительного огня», where under rules 1 to 15 the route was locked
  and the console said the light was lit. A signal with no lenses written
  is asked as before. A recording with an invitation at a signal without
  the lens opens with the note about its rules and plays to another end:
  the command is refused and nothing is locked; 17 (2026-12-26) — a
  route its train has used, or one being cancelled, no longer holds its
  signal, only the sections and switches it still has locked: another
  route may be set from the signal once what it runs over is free, where
  under rules 1 to 16 it was refused as already set; 18 (2026-12-26) — a
  reception onto a part of a track, up to the closed signal that divides
  it, shows three yellows and the signal before it the yellow flashing,
  where under rules 1 to 17 it showed two yellows (one, straight). A
  recording made on a real route with such a reception (Krasnodar-1's
  parts Б, Павловск-I) opens with the note about its rules and ends with
  that aspect in its state.

## Recordings as tests

`tests/data/signalling/*.json5` are recordings; the test
`openrts.signalling_replay` plays every one of them, of every version, and
fails when an end differs. So a dispatcher who found something presses
«Сохранить запись» and sends the file, and the developer puts it into
that folder.

```
openrts_signalling_replay                 plays every recording, fails on a difference
openrts_signalling_replay --journal [f]   the same, printing the messages window as it plays
openrts_signalling_replay --train <n> [f] with it: where train <n> (its number or its id) has its
                                          head and tail each time it stops, starts or turns round
openrts_signalling_replay --rebless       where an end differs: writes the new end and today's
                                          rules version into the file and prints what changed
openrts_signalling_replay --generate      writes the program's own recordings anew
```

A change of the rules made on purpose is a step of its own: raise
`rules_version`, run `--rebless`, read what it printed (the lines of the
state that changed) and keep the files it rewrote. Without `--rebless`
the test only fails and prints the same lines.

A change of the line itself (a signal added to a station, a track
moved, a route more or less in the table) changes `infra`. A recording
made before it is refused as one of another line («запись сделана на
другом участке (схема путей другая: …)»), by the program and by
`--rebless` alike: its objects and its routes are not the ones the line
has now. The program's own recordings are then written anew with
`--generate` and compared with the old files by hand. So it was with
rules 5 (the shunting signals at the throats' boundaries): the same
inputs at the same ticks, and the ends differ by the fourteen new
signals only. To see what a tester's old recording does on the changed
line, a copy with the new `infra` value is played (`--data <folder>
--journal`); its end differs, the journal shows where.

The recordings in the repository:

| File | What it shows |
| --- | --- |
| `01-route.json5` | reception and departure routes both ways, a stop by the timetable |
| `02-cancel-delay.json5` | a cancel with the 3 min delay (a train on the approach) and with 4 s (free) |
| `03-invitation.json5` | a false occupancy: the route refused, the invitation held by the right button, the artificial release |
| `04-direction.json5` | a wrong-track departure asked before the stretch's direction: refused; the direction changed; the consents given to no request are refused under rules 14 (made under rules 10) |
| `05-refusal.json5` | «Профессиональные»: refusals as lines, switches in 3 s, shunting into the dead end |
| `06-from-snapshot.json5` | from a snapshot: a burnt lamp, a switch without control, the link lost, a request for control |
| `07-direction-departure.json5` | the same departure in the order rules 11 want: refused, the direction changed, the route set, the train sent by the wrong track; Липовая asks the direction back for its train 2004, a consent refused and, five minutes later, given (written again under rules 14) |
| `08-tester-hour.json5` | an hour of a live ДСП's work at Берёзово from the testers (the twelfth build, rules 11, format 1): 31 routes, seven of them shunting; kept as it was written |

`08-tester-hour.json5` is not made by the program: it is an hour of a
live ДСП's work at Берёзово from the testers (2026-12-19, the twelfth
build, rules 11): 31 routes, seven of them shunting, the unit М5 held
and turned round by hand, every train of the morning led through. It
is in the set as that build wrote it, a file of format 1 with
`rules: 11`, so each run of the test also reads an older build's file
through the step 1 → 2 and must end in the state that build ended in
(tick 41326, hash `9076ceda…`).

### Rules 11 and these recordings

The six recordings made before rules 11 are kept with the inputs they
were made with; each was played under rules 11 and blessed again
(`rules: 11`). Four end in the same state as before: `01-route`,
`02-cancel-delay`, `05-refusal` (the «Профессиональные» rules: its
refusals were refusals already) and `06-from-snapshot`: no route of
theirs stood in the queue. Two end in another state.

- **`03-invitation.json5`**, hash `4459ddb9…` → `85cb27f5…`. *Before:*
  with 9СП falsely occupied the ДСП asked Н → IП at tick 50; the route
  went into the queue as instance 13, and the ДСП took it out at tick 81.
  *Now:* the request at tick 50 is refused («секция 9СП занята») and no
  instance is made; the cancel at tick 81 names an instance that does
  not exist and is refused too. Everything after it plays as it did: the
  invitation, the held button, the artificial release. *What differs in
  the end:* the numbers only: the route instances made after tick 50 are
  numbered one less (`next_instance` 16, was 17, and the `locked_by` of
  the sections and switches those instances hold). *Why:* the refusal is
  rules 11 itself; this is the case the recording is about (the route
  cannot be set, the train is received by the invitation).
- **`04-direction.json5`**, hash `e18f81f7…` → `9dd99f86…`. *Before:*
  the ДСП asked the departure НII → Липовая by track II at tick 20,
  before the stretch's direction; it waited in the queue, the direction
  was changed by the command at tick 51, the route was locked by itself
  and train 2003 left by the wrong track; Липовая's automation received
  it and asked the direction back, the ДСП refused the consent and then
  gave it. *Now:* the request at tick 20 is refused («направление перегона
  встречное»); the direction is changed all the same, and nobody asks
  the route again in this recording, so train 2003 stays on track II of
  Берёзово. Липовая asks the direction back at once (the stretch is
  free; rules 11 to 13); the same two commands refuse the consent (tick 4691) and give
  it (tick 5271), and the direction returns. *What differs in the end:*
  the train is on Берёзово's track II and not on Липовая's track 4; the
  sections, switches and signals its run touched have their first
  revisions; two route instances fewer were made. *Why:* rules 11; the
  order a dispatcher works in now is the direction first, then the
  route. That order, with the train sent, is the new recording
  `07-direction-departure.json5`, so the departure by the wrong track
  is still covered.

### Rules 12, format 2 and these recordings

The seven recordings of the program were played under rules 12 and end
in the states they ended in under rules 11, hash for hash: no train of
theirs meets another on its way. They were blessed again and are files
of format 2 with `rules: 12` now; their inputs and their ends are the
ones they had. The testers' hour, `08-tester-hour.json5`, with its
seven shunting moves ends in its state of rules 11 too and is left as
it was written. A
recording with cars is not among them (they are made on the first line,
which has none): the cars' test in `tests/signalling_test.cpp` makes
one on the district station, saves it and plays it to its hash, and
reads a file of format 1 through the step 1 → 2.

### Format 3 and these recordings

Format 3 (trains by a timetable, `dynamics`) changed no rule: the rules'
version is still 12 and nothing was blessed again. The eight recordings
are read through the steps to format 3 (seven from format 2, the
testers' hour from format 1) and end in their states, hash for hash;
the first line's hash and the district station's are the ones they
were. A recording with `dynamics` is made in the test
(`test_dynamics` in `tests/signalling_test.cpp`): the first line with a
40 km/h block and a rise of 8 ‰, three trains of a timetable, played to
its hash and refused on the line without those speeds and grades.

### Rules 13 and these recordings

Seven recordings of the program were played under rules 13; six end in
the states they ended in under rules 12, hash for hash, and were
blessed again as files of format 3 with `rules: 13`, their inputs and
ends as they were. `07-direction-departure.json5` ends in its state of
rules 12 but for one number: Липовая's reception НД → 4П for the train
sent by the wrong track was asked by the automation together with the
departure at Берёзово (command 17), where under rules 12 it was asked
once the train was two blocks before НД (command 19). The same route,
the same instances, the same release behind the train: *why:* rules 13,
the case the change is about (request 2026-12-20-2, the testers' event
of 2026-12-19: a train sent by the wrong track had no green on its cab
signal over the free stretch until the dispatcher drew it a route to
the next station's entry signal by hand). The testers' hour,
`08-tester-hour.json5`, ends in its state of rules 11 and is left as it
was written. The new rule's own checks are `test_wrong_track_reception`
in `tests/signalling_test.cpp`.

### Rules 14 and these recordings

Five recordings of the program and the testers' hour end in their
states of rules 13, hash for hash: in none of them is a turned track
asked back. The five were blessed again as files with `rules: 14`; the
testers' hour is left as it was written. Two changed, both by the case
the rules are about (the developer's decision of 2026-12-20: the
automation asks for a direction only for a train that needs it):

- **`04-direction.json5`** (rules 10, kept as it was made), hash
  `9dd99f86…` → `a61a2ae4…`. *Before:* Липовая's automation asked
  track II back as soon as the direction had been changed for Берёзово
  (the stretch was free), the ДСП refused the consent (tick 4691) and
  gave it (tick 5271), and the track ran to Берёзово again. *Now:*
  Липовая has no train for track II and asks nothing; both consents are
  refused «уже так» (no request stands), and the track runs to Липовая
  at the end. *Why:* rules 14 itself. Blessed again.
- **`07-direction-departure.json5`**, written again by the program's
  script (`--generate`), hash `578d8f79…` → `89da88cc…`, tick 4852 →
  7912. Without a train of Липовая's it would have lost what it is
  about past the departure (a consent refused and given), so the script
  puts freight train 2004 on Липовая's track II at 50 s, the way 2003
  takes into Липовая's track 4 by НД. Липовая asks for track II for
  2004 once 2003 has left the stretch (08:07:46), the ДСП refuses
  (tick 4711, 08:07:51), Липовая asks again five minutes later
  (08:12:52), the ДСП consents (tick 7751), and ЧII opens for 2004. The inputs before
  are those of rules 13.

The other recordings the program writes (01, 02, 03, 05, 06) were not
written again: their scripts make files that differ from the ones kept
(03 one input less, 06 another end) by changes older than these rules,
so they stay as they were made and were only blessed.

### Rules 15 and these recordings

Rules 15 change the trainer's shunting moves: one with another
coming in after it behind the same signal, and one given an order past
its place there. No recording here has either: each has at most one
shunting unit, М5, and none has an `order`. They change the hostile
routes too, once a receiving track is released artificially: the one
artificial release of the set, in `03-invitation.json5`, is of a section
of the throat, 9СП. Nor is there one under an open signal, which rules 15
close at once. So they end in their states
of rules 14, hash for hash, and were not written again: the seven of the
program keep `rules: 14`, the testers' hour its 11. The rule's own checks
are `test_room_behind` and `test_released_route` in
`tests/signalling_test.cpp`.

### Rules 16 and these recordings

Rules 16 refuse the invitation at a signal whose mast has no lunar-white
lens. The one signal the recordings ask the invitation at, Берёзово's
entry signal Н in `03-invitation.json5`, has that lens, as every train
signal of the trainer's line has. So the recordings end in their states
of rules 15, hash for hash, and were not written again: the seven of the
program keep `rules: 14`, the testers' hour its 11. The rule's own check is in
`tests/signalling_test.cpp` (the trainer's НД with its lenses changed to
yellow, red, yellow), the wire's in `test_invitation_light` of
`tests/signalling_net_test.cpp`. The other rule of 16, the rest of a
shunting route released once its move has turned back and gone, changes
none of them either: no move of theirs turns back on its way.

### Rules 17 and these recordings

Rules 17 free a signal for another route while the last one from it is
still under its train. No recording asks for a route so: they end in their
states of rules 16, hash for hash, and were not written again. The rule's
own check is `test_used_route_frees_signal` in `tests/signalling_test.cpp`.

### Rules 18 and these recordings

Rules 18 change the aspect of a reception its route's database marks with
three yellows. The made-up line of these recordings has no route database
and no divided track, so nothing of theirs changes: they end in their
states of rules 17 and keep their files. The rule's own check is
`test_three_yellows` in `tests/signalling_test.cpp`,
`tests/signalling_net_test.cpp` and `tests/signalling_route_test.cpp`.

### Rules 19 and these recordings

Rules 19 change what a mast without a green or a yellow lens shows
(`native-signalling.md`, "A mast opens with the lights it has"). Every mast of
the made-up line has both, so the recordings end in their states of rules 18
and keep their files. The rule's own checks are in `tests/signalling_test.cpp`
(the same line with other lenses) and `masts_shown` in
`tests/signalling_route_test.cpp`.

### Rules 20 and these recordings

Rules 20 end a stretch's block where the game's own ends
(`native-signalling.md`, "A block ends where the game's does"). The made-up line
has a signal of its own at every joint, so the recordings end in their states of
rules 19 and keep their files. The rule's own checks are `test_blocks` and
`blocks_on_route` in `tests/signalling_route_test.cpp`.

### Rules 21 and these recordings

Rules 21 add receptions up to a signal right behind a switch, the green of a signal
onto a depot's track and shunting routes onto an access track
(`native-signalling-implementation.md`). The made-up line has none of the three, so
the recordings end in their states of rules 20 and keep their files. The rules' own
checks are `test_signal_behind_a_switch`, `test_depot_signals` and
`test_access_track` in `tests/signalling_route_test.cpp`.

### Rules 22 and these recordings

Rules 22 add the level crossings (`native-signalling-implementation.md`). The
made-up line has none, so the recordings end in their states of rules 21 and keep
their files. The rules' own check is `test_crossings` in
`tests/signalling_test.cpp`, on that line with two crossings added.

### Rules 23 and these recordings

Rules 23 let a route run over the place where a wye or a loop turns the odd way
(`native-signalling-implementation.md`, "Where the odd way turns"). The made-up
line has no wye, so the recordings end in their states of rules 22 and keep their
files. The rules' own checks are `test_wye`, `test_wye_by_names` and
`triangles_on_route` in `tests/signalling_route_test.cpp`.

### Rules 24 and these recordings

Rules 24 take the works with no signals of their own off the interlocking
(`native-signalling-implementation.md`, "A works with no signals of its own is
no station"). The made-up line has none, so the recordings end in their states
of rules 23 and keep their files. The rules' own checks are `test_access_track`
and `test_works_by_two_tracks` in `tests/signalling_route_test.cpp`.

### Rules 25 and these recordings

Rules 25 add the trap switches (`native-signalling-implementation.md`). The
made-up line has none, so the recordings end in their states of rules 24 and keep
their files. The rules' own check is `test_trap_switches` in
`tests/signalling_route_test.cpp`.

### Rules 27 and these recordings

Rules 27 add the semi-automatic block (`native-signalling-implementation.md`).
The made-up line has none, so the recordings end in their states of rules 26 and
keep their files. The rules' own checks are `test_semi_automatic` in
`tests/signalling_test.cpp` and `test_semi_automatic_block` in
`tests/signalling_route_test.cpp`.

### Rules 28 and these recordings

Rules 28 add the flank switches that are trap ones and the joints that do not
clear (`native-signalling-implementation.md`). The made-up line has neither, so
the recordings end in their states of rules 27 and keep their files. The rules'
own checks are in `tests/signalling_flanks_test.cpp`. The four-aspect block came
with them and is off: turned on, it will be another version of the rules.

## Pictures of a moment

For the documents and for a bug report a still picture of a recording's
moment is made without opening a window:

```
openrts-arm --play file.json5 --until-tick 3900 --capture out.png
            [--size 1920x1080] [--seat dnc|station] [--show graph,selector]
            [--select signal:Н] [--open faults,trains,files]
            [--script "desk.click:signal:Н;desk.click:section:IП;desk.confirm;step:40"]
```

`--script` does what the mouse would, one step a frame: a click on the
diagram's object, the right button (`desk.confirm`; held: an invitation's
hold), «Подтвердить» of a responsible command (`desk.responsible`), the codes in the
rails over the diagram (`desk.codes:on|off`), a window's button by its action, `step:N` for N ticks; the simulator's own window by
`sim.dnc:bot|none`, `sim.control:<station>:nobody|bot|dc|you`,
`sim.request:<station>`, `sim.ring:dnc|<station>`,
`sim.save:recording|snapshot`, `sim.seat:dnc|<station>`. `--live N` lets
the simulator's time run for N seconds of real time before the picture.
A capture does not keep the windows' layout (the program does, in the
user's folder: `arm/layout-1-dsp.ini`, `layout-1-dnc.ini`) unless
`--layouts <folder>` names where. A capture opens no sound device (its
bells ring unheard); `--no-sound` does the same for a run with a
window. `menu:view` in a script opens «Вид» for the picture.

## From a server's line

On a server's line (`openrts-arm --connect`, native-signalling-implementation.md,
"A server's line") «Сохранить запись» and «Сохранить снимок» ask the server:
it writes the recording of everybody's commands and actions on the line (or
the state now) and sends the text; the АРМ saves the file in its own
records folder. It opens in the simulator like any other, after «Отключиться».

A picture of a console on a server's line is made as in "Pictures of a
moment", with `--connect host:port --nick <name> [--password …] [--seat
<station>|dnc|dnc:<section>,<section>]` in place of `--play` (`dnc` alone:
the ДНЦ of every section of the line). The script starts once the seat's
state has come. The line's time is the server's and runs by itself:
`sleep:S` waits S seconds of real time and `wait:N` N frames (`step:N`,
`speed:` and `pause:` ask the server, where it leaves its time to the
consoles).
`sim.voice:call|answer|join|talk|all[:<station>|dnc]` presses the
selector's buttons. `--linger S` keeps the console on the server for S
seconds after its picture, so that the pictures of several consoles show
each other.

## The history

A server with the interlocking on its route (`--signalling-route`) keeps
the last five minutes of game time of its line in memory, always: a whole
state once a minute and, between them, only what came into the
interlocking from outside, each with its tick:

- the commands of the dispatchers and of the automation, and whose they were;
- what the field said: sections taken and let go, switches, faults;
- the settings: the rules, who holds which station, the ДНЦ's coming and going;
- the clock set by hand.

Beside them, for a look and never for the state: what the route's own
signals show and what their scripts went by, when it changed, and the
differences the comparison found, if it is on (`server.md`, "The two
signallings compared"). Without it the review finds the differences itself:
pictures apart for three seconds and longer.

The interlocking asks nobody the time and draws no numbers, so the same
state with the same inputs gives the same state, byte for byte
(`canonical_text`). `openrts_signalling_history_test <game> <route>
<minutes> [<seed> [<trains>]]` runs trains, routes, shunting, cancels and
turned stretches on an installed route and plays its history again every
minute; `openrts.content.signalling_history` does so on Kuban. At a running
server: `signalling history check`.

The memory is limited (32 MB): on a line that needs more the oldest goes
first, and the server says that it holds less than five minutes. It writes
nothing to the disk by itself.

Code: `include/openrts/signalling/history.hpp`,
`signalling/src/history.cpp`, `server/src/signalling_history.cpp`.

## The case's file

`case-<date>-<time>.json5`: a signal somebody says shows a wrong light
(`server.md`, "A wrong signal reported"), with the history of its line up to
that moment.

- `format`: 1. A newer one is refused by name.
- `head`: one line: when it was made, the game time, the route, the hash of
  its line, of its level crossings and of the route's corrections, the
  program and the rules, which signal, what each side showed, the words of
  who reported it and what he expected. A list of cases reads this line alone.
- `card`: what stood at the signal: both sides, what they went by, the
  route, the sections ahead, the direction of the stretch.
- `history`: the line's last minutes, as above.

It has no name, no address, no chat and no voice of anybody: a player who
asked for a route from his map stands in it as «игрок с карты». The trains'
numbers stay, they are needed. The line itself is not in it, only its hash:
see below.

## A case looked at

`openrts-arm` opens a case («Файл» → «Открыть…», `--play`, or «Ошибки СЦБ:
случаи…») in a window of its own, only to look at: the console beside it
goes on, the trainer's time waits.

- On the left the events: the commands, the signals of both sides, the
  trains, the differences. A click goes to that moment. «Только выбранный
  светофор» leaves what concerns one signal.
- In the middle the station, on the right the signal both ways: the route's
  as it was written down, openRTS's worked out anew.
- Back and forward by 0.1 s and 1 s, by events, by differences, to the
  report; ×1 to ×20. Space runs and pauses, the arrows step.
- «Продолжить копию в тренажёре» goes on from that moment in the trainer.
  The case is not changed. Where on its section a train stood, how long it
  is and where it stops are not known, so it stands at the section's
  beginning, and a train that stood is held.

A snapshot of a server opens the same way: one moment, nothing to play.

The line a case needs is looked for in this order: the server's this
console sits on; the lines kept in `arm-records/lines` (a case fetched from
a server keeps its line there, the last six); the installed route of that
name, if it gives the same line. None: the window says which route it is
of. If the case was made by other rules, or the line's level crossings are
others, it says that too.

## A test made of a case

A recording kept as a test checks the whole state, so any rule changed on
purpose breaks them all, and it is tied to its line's track. A case needs
less: "this signal, at this moment, shows two yellows". Once a case has been
looked into and it is decided what is right there, a developer makes a test
of it, in the same window: «Тест этого момента» on the right, under the
signal chosen.

- «Должен показывать»: what is right.
- «Основание»: the instruction's place («РУ-56-2018, с. 13») or a
  railwayman's answer. Without it no test is made: it would keep somebody's
  opinion, and a mistake would become the right thing.
- «Сохранить тест» writes `arm-records/tests/<station>-<signal>-<time>.json5`.
  If openRTS shows something else there today, the window says that the test
  fails until the rule is mended. That is what it is for.

The file (`signal_test: 1`) holds what the test needs and asks for nothing
else, no map and no game:

- `signal`, `tick`, `time`, `expected`, `grounds`; `shown` and `rules`: what
  openRTS showed when the test was made, and by which rules; `game`: what the
  route's own signal showed; `words`, `from`, `route`, `made`.
- `line`: the piece of the line about the signal: its station and the
  stretches beside it (of a stretch's signal: the stretch and both its
  stations), whole, with their sections, switches, signals, level crossings
  and with their routes. The routes are written out, not found again, so a
  station derived another way later, or another route search, does not touch
  the test. If that piece does not show the same signal through the whole
  history as the whole line did, a wider one is taken, up to all of it.
- `history`: what came to that piece, from the beginning of the case's
  history to the moment.

`openrts_signalling_case_test` plays each file and compares that one signal.

- `openrts.signalling_cases`: the repository's, `tests/data/signalling/cases`.
  Only situations repeated on the learning station go there: a case of an
  installed route carries a piece of somebody's map.
  `openrts_signalling_history_test --learning <folder>` writes the ones the
  program makes itself.
- `openrts.signalling_cases_own`: a developer's own folder, given by CMake's
  `OPENRTS_SIGNAL_CASES` or the environment's variable of that name (it goes
  first). None given, or no such folder: the test is skipped and says so.

What a test does not see: the station's derivation from the map. A signal
wrong because its section or its lenses were derived wrong is mended there,
and the piece in the test stays as it was cut.

Code: `include/openrts/signalling/signal_test.hpp`,
`signalling/src/signal_test.cpp`.
