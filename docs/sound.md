# Sound

Status: the routes' world sounds, the trains' sounds, the cab sound and
what the DLLs post play in the viewer (the sections below).

## Layout

| Part | Where |
|---|---|
| `.sms` scripts, `.ws` world sources | `formats/sound` |
| decoded clips, file lookup | `audio/sound_bank` |
| script runner (activation, triggers, curves) | `audio/sound_instance` |
| output: miniaudio engine and node graph | `audio/audio_engine` |
| route world sounds around the listener | `audio/world_sounds` |
| checks over an installation | `openrts-sound-check <root>` |

- **Runner and output are separate.** The runner drives voices through a
  `VoiceSink`. Tests use a recording sink and the offline engine, which
  renders the miniaudio graph into a buffer with no device.
- **Later spatial audio** (Steam Audio) attaches as nodes in the miniaudio
  graph, without touching the runner.
- **Voices:** up to 1024 heard at once (`AudioEngineOptions::max_voices`;
  256 until 2026-11-09, all voices counted, which a big station's standing
  cars filled with their silent loops within the scripts' 500 m). A looping
  voice set to volume 0 is held where it is, stopped in the graph, and
  takes no place; it goes on from that frame when it is heard again and a
  place is free (until then it waits, silent). Released while held, it
  ends at once. All voices, held ones too, stop at 8192
  (`max_held_voices`), only against voices never let go. The mixer had
  cost the same for a silent voice as for a playing one: 1024 looping
  voices took a third of a core at 48 kHz (9800X3D), 256 a tenth; held,
  1024 cost 0.3 %. One-shots play on.
- **Viewer:**
  - flags `--no-sound` and `--volume <0..1>` (default 0.5). PROBABLE: RTS
    has no volume of its own (no sound key in its `config.ini`, no volume
    set on DirectSound's primary buffer), so 1 is RTS's level and the
    default plays everything 6 dB under it;
  - `--sound-offline` runs the sounds without a device (nothing is heard;
    since 2026-12-20 the mix is made all the same, the frame's time of it,
    so voices play on and end as heard and the output's level is measured):
    with `OPENRTS_SOUND_TRACE` it shows which groups go on, the volume each
    voice starts at (`<file> at volume 3.000 (group 1.00, heard 1.00,
    stream 3.000): 0.0 dB`: the group's, the share heard, the stream's with
    its curve and sources, and what the mixer makes of it before the
    master volume; since 2026-12-25), and what the САВПЭ says, at what
    volume in the mixer and how loud the output is while it plays
    (docs/savpe.md);
  - a volume slider and a voice count in the panel (all, and those heard);
  - world-sound counters in the route section.
  - Automated runs use `--no-sound`.
- **Check tool:** `openrts-sound-check` prints what RTS ignores in the
  installed content.
  - `openrts-sound-check --levels <root> <script> [--heard <share>]
    [--volume <master>] [--channels <n>] [--seconds <s>] [--trace]
    [code ...]` (2026-12-25) tells how loud a script's sounds are, without
    listening: each discrete trigger's sound of the player's train's group
    (or the codes given) played alone, in the cab, through the engine
    without a device. A line a sound: the volume the script gives it
    (group × stream × `<share>`), the mixer's factor in dB (v^1.5, times
    `<master>`: 1 by default, as RTS), the output's peak and RMS in dB of
    full scale (a one-shot's to its end, a loop's last second); with more
    than two channels, each channel's RMS; with `--trace`, the script
    runner's trace on stderr.

## Content (installed)

- **Scripts:** 1056 `.sms`, all read; one of them is a RAR archive named
  `.sms` and is silent.
  - Streams: 13 269; triggers: 60 263.
- **Ignored by RTS** (and by openRTS):
  - 817 triggers, mostly `Dist_Travelled_Trigger`, which RTS does not know;
  - 101 actions with a misspelt keyword:
    - `ReleaseLoopReleasep` in 79 scripts;
    - `Enable_Trigger` in 15;
    - `ReleasLoopRelease` in 5.
- **World sounds:** 131 `.ws` files with 428 sources.
- **Sound files:** 5969 are reached and all decode; 1283 have a loop region.
- **Missing:** 487 file names the scripts use are absent from the
  installation, so those sounds are silent, as in RTS.
- **WAV encodings:** PCM 8/16/24/32-bit and float, 8–48 kHz, mono and stereo.
- **Loop regions:** `smpl` loops are in 1780 files, cue points in 459.

## How rts1.exe reads .sms (CONFIRMED, static analysis)

| Address | Role |
|---|---|
| `0x4DD0EC` | loads a script: groups, streams, triggers, curves |
| `0x4DF894` | reads one action |
| `0x4578C0` | keyword search |
| `0x459B38` | removes comments |
| `0x45B668` | camera flags |
| `0x439DE8` | resource cache, with a sound object "kind" |

### Reading the text

- **Lower case:** the file is lower-cased first (`CharLowerBuffW`).
- **Comments:** `Comment ( … )`, `Skip ( … )` and `_Skip ( … )` blocks are
  blanked out first.
- **Keyword search:**
  - a keyword is searched in the text of the enclosing block, from its start
    and in document order;
  - it matches only with whitespace or the block start before it and `(`
    after it (whitespace allowed);
  - so misspellings never match. `ReleaseLoopReleasep (` is not
    `ReleaseLoopRelease`; `Enable_Trigger` is not `EnableTrigger`.
  - Only the letter case is free.
- **Quirk — fields are found anywhere in the block's text.** A group without
  its own `Volume` takes the first `Volume ( )` of one of its streams.
- **`Tr_SMS` is not required.** Groups are found anywhere in the file.
- **Counts:** `Streams ( n`, `Triggers ( n`, `PlayOneShot ( n`,
  `TriggerActions ( n`, `CurvePoints ( n`, `SoundSources ( n` limit the
  entries read. RTS reads at most n and stops early when fewer are present.

### Triggers

- **Type by exact block name:** `initial_trigger`, `discrete_trigger`,
  `variable_trigger`, `random_trigger`, `event_trigger`.
- **Other blocks** inside `Triggers` (`Dist_Travelled_Trigger`, …) keep
  their place in the list and do nothing. `EnableTrigger ( n )` /
  `DisableTrigger ( n )` count them; `Skip` blocks are not counted, being
  removed.
- **CONFIRMED `EnableTrigger ( n )` / `DisableTrigger ( n )` count from 0**
  (`0x4DF894` reads n as it is, action 8 / 7 at `+20`, n at `+22`;
  `0x4A8C00` runs it: with n below the stream's number of triggers
  (`+24`) it clears / sets the flag 2 of trigger n, which `0x4A8C00` then
  skips; n at or past the number does nothing). The installed content
  numbers both ways (2026-12-03: 79 streams name trigger 0, 131 an index
  equal to the number of triggers, which RTS ignores, 610 either); RTS's
  count is the one that plays. Before 2026-12-03 openRTS counted from 1
  unless a stream named trigger 0: the VL10's radio (its cab `.sms`, six
  triggers, the `Random_Trigger` the sixth, `DisableTrigger ( 5 )` at the
  start, `EnableTrigger ( 5 )` on 261) talked with the battery off
  (testers). Test: `test_radio_switch` in `tests/sound_test.cpp`.
- **Variable names**, exact: `speed`, `variable1`…`variable8`, `distance`,
  `distance_travelled`, `acceleration`, `radius`, plus `_dec_past` /
  `_inc_past`. Curve controllers: `speedcontrolled`,
  `variable1controlled`…, `distancetravelledcontrolled`,
  `accelerationcontrolled`, `radiuscontrolled`.
- **CONFIRMED `speed` and `acceleration`** (`0x44AB7C`, every sound object
  each frame): the speed is the wagon's without its sign (`fabs`, object
  `+204`); the acceleration has the sign of the way the wagon moves
  (`+292`: as it is at a speed of 0 or more, turned below), speeding up
  positive. openRTS gave both with the car's own sign until 2026-11-15: a
  turned section or running back gave a speed below 0, so `Speed_Inc_Past`
  loops never started there (the 3СЛ2М's, testers 2026-11-15) and curves
  read their speed-0 value.
- **Numbers** (PROBABLE: RTS reads them with `_wtof` / `_wtoi`, as in
  `0x44247C` and `0x515434`): what stands at the start of the word, so
  `CurvePoints ( 9 0.0, 0.0 0.2, 0.7 … )` gives 0.2. 113 scripts of the
  new build write curves so (181 curves: the 3СЛ2М of the VL80s, VL80k and
  VL82m cabs, `SOUND\GenPassWag14.sms`, …). openRTS read such a word as no
  number until 2026-11-15: every x of the curve was 0, the curve stayed at
  its last value (0) and the stream silent.
- **CONFIRMED `radius`** (`0x4F6DA9`, the car's step): the car's curve
  radius (Wagon `+0xC4`) without its sign, the straight (0) as 10 000 000,
  written to the car's sound objects (`+0x12C`). The VL80's cab curve
  squeal (`vl80s-cabr.sms`: StartLoop at `Radius_Dec_Past 680`, release at
  `Radius_Inc_Past 680`, volume by radius, 0 beyond 870) needs it: openRTS
  gave 0 on the straight until 2026-11-08, and the squeal went on at full
  volume after the curve, at a stop too.

### Actions

The action of a trigger is the first keyword found in this order:
1. `TriggerActions` — its entries are read the same way;
2. `SetStreamVolume`, `DisableTrigger`, `EnableTrigger`;
3. `DisableStream`, `SuspendStream`, `EnableStream`;
4. `HaltPlayback`, `PostTrigger`;
5. `IncreaseVariableValue`, `SetVariableValue`;
6. otherwise `ReleaseLoopRelease`, `ReleaseLoopReleaseWithJump`;
7. otherwise `PlayOneShot`, `StartLoop`, `StartLoopRelease`.

- **`Fade ( s )`** is read anywhere in the action and applies to any of
  them.
- **Selection:** `SelectionMethod ( RandomSelection )` selects randomly; any
  other value, or none, selects sequentially.
- **A player inside a player** (MaDaDev, 20 scripts of the install: the
  2ЭС4К's typhon `StartLoopRelease ( 1 StartLoopRelease ( 1 File (
  "tifon.wav" -1 ) ... ) )`, the ВЛ82м, ЭС1, ВЛ85, ЭП20, ЭП1М, 2ЭС6, ВЛ10):
  a player without files of its own plays the inner one's (PROBABLE: RTS
  plays these horns; its File search not traced). openRTS since
  2026-11-14; before, those sounds were silent.

### How RTS plays a sound (CONFIRMED 2026-11-04)

- **The wave** (`0x4DF378`): only `fmt `, `data` and `smpl` are read; `cue `
  is not. Each `smpl` loop is kept as byte offsets (start, end × the block
  size). A file without `smpl` gets one loop: the whole data.
- **The buffer** (`0x4AA178`): a DirectSound buffer is made for each start
  with just the bytes it plays, flags `0xAA` (volume, frequency, software,
  static). No pan and no 3-D: RTS does not place sounds, it only sets
  their volume.
- **What a start puts in it** (`0x4A8C00`):
  - `PlayOneShot` and `StartLoop`: the whole file;
  - `StartLoopRelease`: from the file's start to the loop's end, looped as
    a whole, so the part before the loop plays on every pass. Only when the
    group comes on again (`0x4A9BA8`) or a stream's triggers run again
    (`0x4A9A18`, object flag 4) is it the loop alone;
  - `ReleaseLoopRelease` stops the looping: the buffer plays to its end,
    which is the loop's end;
  - `…WithJump`: from (data length − the place reached), or from the loop
    start when that is past it; with the loop alone, from the place reached;
    on to the end of the file.
- **Each update** (`0x4A78A0`): volume = the stream's volume × the volume
  curve × the object's volume × `Attenuation` by distance
  (unless the curve is distance-controlled), × the fades, to the buffer as
  `log10(volume) × 3000` hundredths of a dB (floor −10000). Frequency: the
  curve's value in Hz (100 000 at most); below 100 Hz the sound is silent.
- **Content (ChS4t):** `ezda`, `al4545`, `transform`, the fans and the
  compressors have `smpl` loops, and most of them begin quiet: by the code
  above RTS's loop falls to near silence at each pass (`chs4t_comp`,
  `vent_vu`, `al4545`). openRTS loops the `smpl` region instead (level even
  across the seam); `vent_vu`'s seam steps 3.3 times the wave's usual step.

### How a stream runs its actions (`0x4A8C00`, CONFIRMED 2026-11-04)

- **A stream plays one sound at a time.** It has one sound buffer and is
  busy while that plays.
  - `PlayOneShot` on a busy stream is ignored.
  - **CONFIRMED 2026-11-28** (`0x4A8C00` case 2, `0x4A7C64`): a
    `PlayOneShot` of several files selected in order plays them one after
    another, from the first each time, the stream busy till the last has
    played (a missing file ends it); selected at random, one file. The
    САВПЭ's announcements are made so (`Usavp.sms`: "следующая", the
    station, "двери закрываются"); openRTS played one file a trigger, the
    next one the next time, until 2026-11-28 (testers: the station names
    lost, later in a jumble).
  - `StartLoop` / `StartLoopRelease`: ignored while the stream's loop is
    looping. If the stream is busy otherwise (a one-shot, or a released
    loop playing out), that sound is stopped and the loop starts anew.
  - `ReleaseLoopRelease` and `…WithJump` do nothing on a stream that is not
    busy.
- **`ReleaseLoopRelease`** without `Fade`: the buffer stops looping and plays
  its current pass to the end. With `Fade`: it fades out.
- **`ReleaseLoopReleaseWithJump`** stops the buffer and goes on from another
  place, once:
  - from (length − the place it had reached), so it plays as much of the
    file's end as it had played of its start; with a loop, not before the
    loop's start (the buffer runs from the file's start to the loop's end,
    above);
  - the loop alone (the group come on again): from the current place to
    the end of the file.

  A loop started and released with a jump in the same frame therefore
  plays almost nothing. The new buffer plays once, with a `Fade` too (the
  fade timers are set, the buffer is played without looping).
- **Content (2ЭС4К, case 6 re-read 2026-12-20):** the cab's and the outside
  typhon (`xES4k-cab.sms`, `xES4k-eng.sms`: 8 `HaltPlayback` and
  `StartLoopRelease`, 9 `…WithJump`; 8 / 9 come as the horn, on Space, goes
  on / off, once each). `Tifon.wav` has a `smpl` loop
  at frames 5904–23183 of 93 292 (0.12–0.48 s of 1.94 s); after it come
  0.57 s more of the horn and 0.9 s of its decay. By the code above the
  jump lands in the file's last 0–0.48 s, 13–20 dB under the horn, yet
  testers hear RTS play the horn out to its end (UNKNOWN why: rts1.exe has
  no other path for it, and its wave loader converts nothing). openRTS
  keeps the part after the loop whole ("Actions" below).
- **Codes per frame** (`0x4A8284`): before the streams, the queue goes
  through the trigger pairs (`0x4A874C`). A sound object that takes 1700
  codes within 2000 updates stops taking codes ("Sound object generates too
  many discrete triggers"). The codes in the group's
  `NonDistributableTriggers` do not count. They are also the codes a
  network game does not send to the other players (`0x4639`,
  `reverse/multiplayer.md`).
- **Content (ChS4t, `chs4t.dll` `Run` `0x4064F4`):**
  - with the auxiliary compressor on (switch 22 at "[ВК]"; the DLL's `Init`
    puts it there for a running start), the DLL posts 67 every frame while
    its pressure `var[19]` > 0 is still rising, and 68 while it is above
    7.0;
  - the pressure rises towards 7.0 + 0.7 per compressor, so above 7.0 both
    codes come every frame, for good;
  - `ev_CHS4t-cab.sms` starts `kompr_pant2.wav` (0.56 s, no cue points)
    with 67 and releases it with a jump with 68, and lists 67 and 68 as
    `NonDistributableTriggers`. In RTS the compressor falls silent at 7.0.

### Stream `Sources` (PROBABLE, static: 0x4DD0EC and its exception table)

- **`Sources ( n i … )`** points a stream at the group's `SoundSources`
  entries (indices from 0).
- **An index at or beyond the group's `SoundSources` count** throws inside
  a try block of the loader. Its handler (0x4DDE32):
  - logs message 0x39, "Error when loading sound sources in %s";
  - leaves the stream without sources;
  - goes on loading. The stream still plays, at the object.
- **Installed content:** 232 such references in TRAINSET (45 scripts), e.g.
  the ED4M, 2TE10, VL10K and TEM2 exterior scripts, which have no
  `SoundSources` at all.
- **A script that fails as a whole** (any other exception) is caught in
  0x4A72D4: message 0x23, "Failed to load sms-file %s"; that object has no
  sound.
- **openRTS:** a stream with a bad reference has no sources and plays at
  its own volume. The cab script's sources set its streams' volumes
  ("Rooms and sound proofing", below).

### Unknown to RTS

RTS ignores these, and so does openRTS:
- `Dist_Travelled_Trigger`;
- `Mono`, `Ignore3d`, `LoadAllWaves`;
- `TrackType` (an Open Rails extension);
- `SequentialSelection` as a keyword (sequential is simply the default).

### Groups by owner

The sound object's kind decides which `ScalabiltyGroup` is used. It is the
first match in file order, not by number:

| Owner | RTS kind | Group |
|---|---|---|
| `.ws` sources, crossings, pickups | 6 | the first group |
| weather and environment | 8 | the first group; activation distances 0 (none) |
| the player's train | 5 | group 7, else the first group |
| other trains | 7 | the first group numbered 5 or 0 |
| a car's own script, as its `.eng` / `.wag` loads it | 0 | group 0 only |

**Another player's train in a network game** (`0x4F0BC8`, the car load:
a train of kind 2 with flag `0x10000` while playing through the network;
static, PROBABLE: a branch for an unknown mode, `dword_61D31C+4`, is left
out): an engine neither cold nor AI (`LocoFlags & 0x88` = 0) gets kind 5,
like the player's own; any other engine that is not cold kind 7; a cold
engine and a wagon keep their script as loaded, kind 0. So another
player's ED9M sounds its horn and whistle, which only its head cars'
group 7 has. openRTS does the same for remote engines, deciding when the
car's sound is made. Its wagons play as another train's (kind 7, group 5
or 0), not kind 0 (2026-12-10, testers: in RTS another player's cars are
heard). Kind 0 left the cars whose script has group 5 alone silent: 260
cars on `mdd_zvukvag/SOUND1/vnesh.sms`, the UZ "4 capitals" passenger cars
among them. RTS may make the object again elsewhere; that is not traced.
A TRAFFIC train the server drives (`server.md`, "Traffic") is heard as a
traffic train: every car as kind 7, its engines' `Variable1` /
`Variable2` from the seeming throttle (`traffic.md`) that the client works
out from its acceleration in the server's positions and the speeds a
console set (`0x4508`). As another player's, its engines' group 7 waited
for variables no owner sends: only its wheels were heard.

### Activation

- **Defaults:** activation within 500 m. Deactivation beyond 550 m; when
  `Deactivation` exists without `Distance`, the activation distance + 50.
- **Cameras:** a camera listed in both `Activation` and `Deactivation` stays
  active (RTS clears its deactivation flag).
- **CONFIRMED (observed in RTS) — a group without `Activation` cameras plays
  for any camera.**
  - This covers all 28 such groups installed. All of them have no
    `Activation` block at all.
  - Among them is `SOUND/CROSSING.SMS`: in RTS the crossing is heard from
    the cab and from outside alike.
  - Not traced: the RTS runtime code that tests the camera flags.

## openRTS runtime (PROBABLE where not stated)

### Activation

- **CONFIRMED (`0x44AB7C`, the sound objects' update; flags `0x45B668`):**
  the camera flags of a group (`+32`): `Activation` CabCam 2, PassengerCam
  4, ExternalCam 8; `Deactivation` 0x10 / 0x20 / 0x40 for the same cameras.
  - Outside (the free and the external camera, on foot, the head out of a
    window): ExternalCam groups.
  - In the train (walking, seated): CabCam groups of the player's train's
    objects while a cab is loaded, PassengerCam ones while a salon is, and
    ExternalCam groups of anything not in the player's train (other trains,
    the world, the weather).
  - So `rain_in.sms` / `snow_in.sms` (CabCam, PassengerCam) never start:
    the weather belongs to no train. In the cab `rain_ex.sms` plays through
    the room's share ("Rooms and sound proofing", below).
  - openRTS (`TrainView::sound_camera`): the engineer in the driven car:
    cab; in another car of the train: passenger (the ED9M's scripts list
    PassengerCam); on foot outside or the head out of a window: external;
    other trains, the world and the weather: external.
- **CONFIRMED going off (`0x4A9CF4` → `0x4A9A84`):** every voice stops; a
  stream that was looping keeps its current trigger (flag bit 0) and the
  buffer position of a `StartLoop` (state `+64`); others forget theirs.
- **CONFIRMED going on again (`0x4A9BA8`):** every trigger marked current
  fires again (the loops resume at their position), random triggers wait
  their minimum delay; trigger and stream states are not reset.
- **CONFIRMED while off:** the object's 96-entry queue of discrete codes is
  not run (`0x4A8284` runs only for an active object); the codes run at the
  next active update.
- **Variables (`0x4A8284`):** each variable keeps its value of the last
  run beside the new one. A variable trigger fires when the two lie on
  either side of its threshold, after the queued codes. At the end of the
  run the values become the last ones.
- **An object that is off (`0x4A8C00`):** a branch for it (flag 2 clear)
  takes the triggers' states only: a loop marked current or not, triggers
  and streams enabled, volumes, variables; no sound. Whether `0x4A8284`
  runs for the player's exterior object while the camera is in the cab is
  not traced. Either way a loop let go at a threshold its variable passed
  meanwhile is off when the object comes on.
- openRTS (`audio::SoundInstance`):
  - the first activation enables every trigger, runs the streams at volume
    1 and fires the `Initial_Trigger`s;
  - later ones resume the remembered loops (the position from the loop's
    age);
  - the codes queued meanwhile (up to 96) count for their states only
    (`catch_up`, since 2026-11-08): a loop they started plays, one they
    released does not, triggers and streams are enabled or disabled,
    volumes and variables set; a one-shot is not played. RTS runs them all,
    so a horn blown in the cab sounded when the engineer stepped out or put
    his head out of the window, however long after;
  - since 2026-12-07 the variable triggers too: at each update while off,
    the ones its values crossed (but `Distance`'s) go into the queue after
    that update's codes and count for their states at the activation.
    Before, a group that came on took its variables from their current
    values, and what they had crossed meanwhile was lost. Testers: the
    ЧМЭ2 started from the cab; outside, its start loop (let go at
    `Variable4` past 190) went on for ever and its idle loops (started
    there) were silent;
  - the codes and crossings of the update in which the group goes off wait
    as well (before 2026-12-07 they were lost);
  - before (until 2026-11-01) every activation fired the initial triggers
    again and the loops a DLL had started were lost after a trip into the
    cab.
- The free camera of the viewer counts as `ExternalCam`.
- **A margin going off** (openRTS, 2026-11-24): an active group whose
  deactivation distance is not beyond its activation one goes off only 5 %
  (at least 2 m) past it. RTS tests the
  same distance every frame (`0x44AB7C`) without one; the ЭР9П's motor
  cars (`Activation` and `Deactivation` 50 m) stood at the edge and their
  TED came and went every few frames.
- **Deactivation distance below the activation distance** (four installed
  groups: the ED4M, ED9M and EP2D `engMotor` scripts, 1000 / 300 m):
  deactivation wins. Between the two distances the group stays silent
  instead of starting and stopping on alternate updates. RTS's runtime test
  is not traced.

### Rolling stock in the viewer

- **Group by role:** the player's train (the driven one) plays group 7,
  other trains (traffic, standing) the first group numbered 5 or 0, as
  RTS chooses for kinds 5 and 7. A car whose script has no such group is
  silent, e.g. the ED4M head cars on a train that is not the player's. A
  train that changes role gets its sounds rebuilt.
- **Heard from outside (openRTS, 2026-12-10):** a train that is not the
  player's, and his own while he is not in it, is heard by the external
  camera only. Of the groups its kind may use, in the same order, it takes
  the first that camera activates; a group listing no camera counts. Only
  when there is none does it fall back to RTS's choice
  (`SoundScript::select_group`, `outside`). `plazkart.sms` (UZ passenger
  cars) has group 5 for the passenger view only, then 3 and 0 outside:
  another train's cars took 5 and were silent from outside; now they take
  0.
- **Clips are loaded before anything plays:** every car's script, group and
  clips first, then the updates. Before, the first car of a kind decoded its
  files while the cars before it already played; the same loops then ran a
  fraction of a second apart and sounded like an echo.
- **Random loop phase (openRTS choice, on by default, "Car loops start at
  random points" in the train panel):** `StartLoop` voices begin at a random
  frame. The same loop on twelve cars otherwise adds up in phase: one loud
  point with comb filtering instead of a train-long sound.
  - RTS (PROBABLE, 0x4A8C00): a voice starts at 0, or at a position kept in
    the stream state (+64) when there is one; no random offset seen.
  - `StartLoopRelease` voices and one-shots start at 0: their beginning
    matters (a start-up sound, a knock, a horn). Since 2026-11-28 one with a
    loop region began up to a quarter of a second into its attack, so two
    sections' engines started in one frame were not in step; since
    2026-11-30 only when another car started the same clip within a tenth
    of a second (`set_random_loop_phase`'s car). Alone it began late, and a
    horn whose outside set is heard in the cab (the ЭД4М's x_horn.wav with
    the cab's horn.wav, the cab's always from 0) sounded twice.

### Triggers

- **`Variable_Trigger ( X_Inc_Past v )` / `_Dec_Past`:** fires when X
  crosses v between two updates.
- **First update after activation:**
  - `Distance` is evaluated as if the listener came from outside, so a
    station loop starts when the camera appears inside its range;
  - other variables start from their current value; what they crossed
    while the group was off counted already (Activation above).
- **`Random_Trigger`:**
  - fires after a delay drawn from `Delay_Min_Max`, again and again;
  - `Volume_Min_Max` scales that sound;
  - re-enabling draws a new delay.
- **`Discrete_Trigger ( code )`:** codes come from the simulation, a DLL or
  `PostTrigger`.
- **RTS `DiscreteTriggerPairs`** (`0x4A87C8`):
  - an On code is dropped while its pair is known to be on, an Off code
    while it is known to be off;
  - before a pair's first code both pass;
  - a Halt code sets the pair off.

  The DLLs read the states (`RTSIsSMSTriggerOn`,
  `reverse/train-dll.md` §19).
- **`Event_Trigger`:** `WagonOnJoint` / `WagonOnJunction` /
  `WagonOnAnyJoint` events from the train.
- **`ORTSDay_Trigger` / `ORTSNight_Trigger`** (openRTS, 2026-11-18): a
  trigger with actions like any other, fired when day or night comes, and
  as the sound comes on, the one of the time it is. Night is as the night
  textures have it: from the environment's sunset to its sunrise
  (`RtsSkyState::night`). For the routes' `.ws` sources; other sounds are
  not told the time, and neither fires. A time that changed while the
  sound was off (the listener away) is caught up when it comes on again:
  a stream last on one of them takes the one of the time now. RTS does not
  know them and skips them (each keeps its trigger index), so a script
  with them still loads there. Birds by day and crickets by night:

  ```
  Streams ( 2
      Stream ( Triggers ( 2
          ORTSDay_Trigger ( StartLoop ( 1 File ( "birds.wav" -1 ) SelectionMethod ( SequentialSelection ) Fade ( 5 ) ) )
          ORTSNight_Trigger ( ReleaseLoopRelease ( Fade ( 5 ) ) ) ) )
      Stream ( Triggers ( 2
          ORTSNight_Trigger ( StartLoop ( 1 File ( "crickets.wav" -1 ) SelectionMethod ( SequentialSelection ) Fade ( 5 ) ) )
          ORTSDay_Trigger ( ReleaseLoopRelease ( Fade ( 5 ) ) ) ) ) )
  ```

  `Fade` makes the one come in and the other go over five seconds. Any
  action works there: a `PlayOneShot` (a cock crowing at dawn),
  `EnableTrigger` / `DisableTrigger` (a `Random_Trigger` of dogs barking
  only at night). Test: `test_day_night` in `tests/sound_test.cpp`.
- **Indices:** `EnableTrigger` / `DisableTrigger` count from 0, as every
  stream's (Triggers above).
- **CONFIRMED the cab's doors and windows** (`0x438708`, `0x46AF1C`): an
  `InteriorDoor`'s or `InteriorWindow`'s `SMSTriggers ( open shut )` (door
  `+0x74` / `+0x76`, window `+0x60` / `+0x62`; 0 none) is posted when it
  starts to open (the first) or to shut (the second), to every sound of
  its car: the exterior script (Wagon `+0x178`), `+0x174`'s `+0xCC`, an
  engine's cab script (`+0x1BC`'s `+0x10`) and each library's. The VL80's
  cab scripts play `door_open.wav` / `door_close.wav` on 48 / 49 and
  `win_open.wav` / `win_close.wav` on 200 / 201. openRTS
  (`CabView::take_sounds`, `TrainView::post_cab_sounds`) did not read them
  before 2026-11-08: the cab doors and windows were silent.

### Actions

- **One sound per stream**, as RTS (2026-11-04, "How a stream runs its
  actions" above).
- **`PlayOneShot`:** plays a file once, unless the stream plays something.
- **`StartLoop`:** loops the whole file.
- **`StartLoopRelease`:** plays into the loop region and loops it. The
  region comes from the first `smpl` loop, else the first two cue points.
- **Both starts** leave a looping loop alone; anything else the stream plays
  stops and the loop starts anew.
- **`ReleaseLoopRelease`:** leaves the loop; the current pass plays to the
  end.
- **`…WithJump`:** from (length − the place reached, found by the voice's
  cursor), not before a loop region's start, on to the end of the file; a
  loop started inside its region (the group come on, a loop going on)
  plays on from where it is. Until 2026-12-01 every loop with a region
  did, so a horn tapped (the ЭР9П's `tifon.wav`, its region 0.49–1.42 s
  of 1.78 s) sounded 1.7 s, in RTS a moment (testers).
  Started and released in one update, the sound stops at once (the ChS4t's
  auxiliary compressor above 7 atm: silent, as in RTS).
  - **Let go inside its loop region** (2026-12-20), it never goes past the
    region's end: the part after the loop plays whole. The 2ЭС4К's
    `Tifon.wav` (region 0.12–0.48 s of 1.94 s, then 1.46 s of horn and its
    decay) landed in its last half second, so the horn cut off at the
    release (testers: RTS plays it out). Where the part after the loop is
    no longer than the part before it (the ЭР9П: 0.36 s after, 0.49 s
    before), every place stays RTS's.
  - **Let go in its attack** (a tap; 2026-12-28), it goes on from the last
    place of the part after the loop where it is as loud as at that moment
    (within 3 dB, over 20 ms), never later than RTS's place. The ЭП2Д's
    `x_tifon.wav` (attack 0.28 s, loop to 0.65 s, then 0.63 s of the horn
    and its decay), tapped for 0.2 s, went by RTS's rule to the file's last
    0.2 s, 23 dB quieter, and was cut off; in the cab the end is a file of
    its own and was heard (testers: "cut off, from outside only", not so in
    RTS). A short horn stays short (the ЭР9П: RTS's places). A part after
    the loop longer than 4 s (a fan or a compressor running down): always
    RTS's place.
  - **After a jump** the rest plays once, with a `Fade` too (RTS case 6).
    Until 2026-12-20 a jump with a `Fade` kept looping while it faded.
- **`Fade`:** a started loop fades in, a released loop fades out and stops.
  A one-shot starts at its volume (CONFIRMED, `0x4A8C00`: `PlayOneShot`
  sets no fade timer, `StartLoop` and `StartLoopRelease` set both to the
  action's `Fade`). openRTS faded one-shots in until 2026-11-18: the ЭД9М's
  doors (`PlayOneShot ( ... Fade ( 2.0 ) )`) swelled for two seconds
  (testers).
- **`EnableStream` / `DisableStream` / `SuspendStream` (index from 1):** a
  disabled stream stops its voices; a suspended one keeps them but its
  triggers pause.
- **`PostTrigger ( code )`:** delivers the code in the next update.
- **`SetVariableValue` / `IncreaseVariableValue ( variable value )`:** they
  replace that input from then on.

### Volume, pitch and position

- **Volume:** group volume × the stream's volume × volume curve × fade.
  The stream's volume (RTS stream state +36) starts as its `Volume`;
  `SetStreamVolume` and a random trigger's `Volume_Min_Max` replace it
  (`0x4A8284`, `0x4A7C64`), they do not multiply it. Until 2026-11-23
  openRTS multiplied them: the ЭД4М / ЭД9М motor cars' gear streams
  (`Volume ( 0.1 )`, `SetStreamVolume ( 0.3 )` by the speed) were all but
  silent.
- **Curves:** `VolumeCurve` / `FrequencyCurve` are linear between points and
  clamped at the ends. `Granularity` is not used.
- **Frequency:** the frequency curve gives Hz; pitch = Hz / the file's sample
  rate.
- **Positional voices:**
  - they are panned by direction (openRTS, 2026-11-12: by its own balance
    law, `audio::pan_depth`: ahead and behind both sides at full level, as
    RTS plays every sound; fully to one side the other side at 0.3);
  - before, miniaudio's spatializer panned them: a sound straight ahead got
    half its level on each side (6 dB down), to the side 1 and 0.2, so every
    sound outside (the running gear, the horn, other trains) was 3 to 6 dB
    quieter than the cab's own, heard at the listener unpanned, and than in
    RTS: outside or with the head out of the window the train sounded
    quieter than in the cab;
  - distance attenuation is off, because scripts carry their own distance
    curves (rolling stock: reference / distance beyond 15 m, openRTS);
  - weather and environment sounds are not positioned (`Ignore3d` itself
    is unknown to RTS);
  - nor are the sounds heard at the listener: the cab's own script inside
    and the library sounds in the car (2026-11-04). Placed at the head, a
    frame's travel away from the listener once the train moves (1 mm at
    1–2 km/h), they were panned by turns and lost up to half their power:
    miniaudio pans a source farther than 1 mm, and one straight ahead gets
    0.5 per channel. RTS places no sound at all (above).
- **CONFIRMED, ported (2026-11-12):** `0x4A78A0` sets DirectSound's volume
  to 3000 × log10(v) hundredths of a dB: 30 dB a decade, an amplitude of
  v^1.5; from v = 1 up −1 (0 dB, full), at most −10000. openRTS
  (`AudioEngine::set`) plays v^1.5, 1 from v = 1 up; before, v (so the
  quieter streams, volume 0.25 say, were twice as loud as in RTS: 0.25
  against 0.125).
- **CONFIRMED, ported (2026-11-08): objects with flag 0x20 fade with
  distance** by the `Attenuation` rule (`0x4A7764`, below), the default rule
  for a stream without one, unless the stream's volume curve is distance
  controlled (`0x4A78A0`). Rolling stock has no such flag.
  - **Which objects:** `.ws` sources (`0x41B6D0`); level crossings
    (`0x4210D9` gives crossing.sms's object 0x22); `AuxLibrarySoundExternal`
    (`0x56DC3C`, not yet in openRTS).
  - **openRTS:** `SoundInputs::fades_with_distance`, by the distance
    variable. Before, a crossing's bell (Novokuznetsk's crossing.sms has no
    curves) was as loud at 300 m as beside it.
- **Stereo files in space (openRTS, 2026-11-08):** a voice placed in space
  (panned or positional) plays a stereo file as its mono mix.
  - **Why:** miniaudio pans a stereo source's channels only weakly.
    Novokuznetsk's crossing bell (`sig_us_d.wav`, stereo 44.1 kHz) sounded
    as if inside the head.
  - **Not RTS:** RTS places no sound at all.
- **A device with more than two channels (openRTS, 2026-12-25):** 5.1,
  7.1; PROBABLE: also the 7.1 Windows shows a program while its spatial
  sound for headphones is on. The voices are mixed in stereo, as on a
  stereo device, and the mix is spread over the device's channels
  (`SpreadNode` in `audio/src/audio_engine.cpp`): the left side into every
  left channel, the right into every right one, half of each into the
  centre ones and the subwoofer.
  - **Before:** miniaudio turned each voice into the device's channels by
    itself: a mono file into every channel at full level; a stereo file
    into the front and the side pairs alone; nothing panned. Every voice
    placed in space (mono, above) and every mono file came from 6 channels
    of a 5.1 device and 8 of a 7.1 one, the stereo files heard at the
    listener (a cab's motors and horn, the Brakes library's КЛУБ, 395 and
    ЭПК) from 4: those were 1.5 to 2 times quieter than the rest (3.5 to
    6 dB), and no direction was heard.
  - **Now** a stereo file is in every channel too, as loud as a mono one:
    1.5 times louder than it was on a 5.1 device, 2 times on a 7.1 one. A
    mono file and a voice straight ahead stay as they were; a voice to one
    side is panned as on a stereo device (the far side at 0.3).
  - **A stereo or mono device:** nothing changes.
  - **Not RTS:** that plays everything through the front pair (PROBABLE:
    its DirectSound buffers have no 3-D, `0x4AA178`). openRTS keeps what it
    played there so far.
  - **Checked:** `openrts.sound` (eight channels and six against two: a
    mono file and a stereo one heard at the listener, a voice placed ahead
    and one to the right, the echo: every left channel as the left, every
    right one as the right, the centre and the subwoofer half of each);
    `openrts-sound-check --levels` with `--channels 8` on the Brakes
    library's script: `KLUB_beep.wav` (stereo) at −13.4 dB RMS in each of
    the 8 channels, before in 4 of them; `KLUB_BTN.wav` (mono) in all 8.
    Not checked: a device (the engine without one, miniaudio's own places
    for 6 and 8 channels).
- **Resampling (openRTS):** a file whose rate is not the device's is
  resampled as it plays, by miniaudio's linear interpolation without a
  filter. A noise-like sound loses its highs and some level, a tone
  nothing. On a 48 kHz device the 395's air sounds (44.1 kHz) come 1.5 to
  2.3 dB under their files (`kran395poezd.wav`: its loop −24.9 dB RMS in
  the file, −27.1 dB out), the КЛУБ's beep 0.1 dB. Measured with
  `openrts-sound-check --levels` (2026-12-25); not changed. UNKNOWN: how
  RTS's DirectSound resamples.
- **The rate mixed at (openRTS, 2026-12-26):** the device's own, at most
  48 kHz (`AudioEngineOptions::most_rate`); Windows turns the mix into the
  device's rate. Before, a device set to 96 or 192 kHz was mixed at that:
  every voice resampled to it, no sound of RTS being above 48 kHz. 1000
  voices heard took 4.2 ms of each 10 at 48 kHz, 8.0 at 96 and 13.6 at 192
  (9800X3D): more than there is, so that the output played in shreds. The
  log tells the output at the start (the system, the rates, the periods,
  no device's name) and, once a minute, that the mixing does not keep up
  (`SoundWatch`, `AudioEngine::take_load`).
- **UNKNOWN:**
  - whether RTS adds DirectSound 3D rolloff on top of the curves;
  - how RTS applies `Granularity`, `Priority` and the voice limits;
  - where RTS takes the resume position (+64 of a stream's state) from.
- **CONFIRMED (test):** scene coordinates are MSTS and are mirrored in X for
  miniaudio. A source on the camera's right (+X while looking along +Z) is
  louder in the right channel.

### Files and openRTS variants

- **Lookup order:** a `File ( "name" )` is looked up next to the script,
  then in the global `SOUND` folder.
- **Compressed variants:** openRTS prefers a file with the same name and a
  compressed extension (`.ogg`, `.flac`, `.mp3`) next to the WAV. Content can
  ship WAV for MSTS/RTS and a smaller file for openRTS with one script.
- **Other formats:** a script may also name such a file directly; MSTS/RTS
  then cannot play it.
- **Decoding:** miniaudio decodes WAV, MP3 and FLAC; Ogg Vorbis goes through
  `stb_vorbis`.
- **Not supported yet:**
  - Opus — it needs libopus and opusfile; miniaudio has a decoder for them;
  - loop tags (`LOOPSTART` / `LOOPEND`) in compressed files.
- **Script-level variant, possible now:** the group selection above shows
  that RTS picks by number only 7, 5 and 0, otherwise the first group in the
  file. A group with another number placed after the RTS groups is never
  chosen by RTS. openRTS can use it for its own variant — the number and
  the rule are still to be agreed.

## In the background (2026-11-14)

- **RTS** falls silent as soon as its window is not the one in front:
  minimised, or behind another window. Its buffers (`0x4AA178`, flags
  `0xAA`, above) have neither `DSBCAPS_GLOBALFOCUS` (0x8000) nor
  `DSBCAPS_STICKYFOCUS` (0x4000), and DirectSound mutes such buffers when
  the program loses the focus (CONFIRMED for the buffers made there).
  Its world runs on, so one misses a vigilance device's whistle (ТСКБМ,
  ЭПК) and gets the brakes (a tester, 2026-11-14).
- **openRTS** plays on. Its output is miniaudio's (WASAPI, shared), which
  no window's focus touches. The main loop steps the world, the DLLs and
  the sound whether the window is in front, behind or minimised (at most
  30 frames/s in the background). `--capture-minimise` minimises the
  window from 0.3 to 0.7 of `--capture-at` and logs once a second: on
  Kuban's "Кубанский выльник" (`--sound-offline`) 30-32 frames a second,
  the clock 1 s a second, the voices kept, the sound not paused.
- **The setting** "Sound in the background (minimised or behind another
  window)", in the start menu's Settings and the panel's General: plays as
  in front (the default), quieter (a third, about -10 dB) or off; only the
  volume changes, the world runs on (remembered as `background_sound`).

## The mixer (2026-12-12)

Not in RTS (one volume for everything). The testers asked for the
dispatcher's voice over a running diesel, and the user for a volume per
kind of sound. Each voice and stream has a category
(`audio::SoundCategory`), and each category a volume, a factor on its
voices' own under the overall volume (`AudioEngine::set_category_volume`;
0..100 %, the voice chat's 0..400 %):

| Category | What |
|---|---|
| own train | every sound of the train he drives or helps on: its cars' `.sms`, the cab's, the aux libraries', arcs at its pantographs, wheel flats, brake squeal, САВПЭ |
| other trains | the same of every other train (AI, traffic, the other players') |
| weather | rain, snow (the `environment` scripts), thunder |
| surroundings | the world's sounds (`.ws`), crossings, loading, the console's bell; anything else |
| voice chat: radio | the others on the radio, and his own voice in the settings' check |
| voice chat: dispatcher | the dispatcher (ДСП console) |
| voice chat: nearby | heard directly: aloud within its reach, or within 15 m (`net.md`) |

A `SoundInstance` takes its owner's category (`sound_category_of`) and
gives it to its voices as they start; the train view sets each car's
instances to its own train's or another's every frame, so a train he
takes over or leaves changes at once. Shown in the start menu's Settings,
the panel's General ("Mixer") and the voice chat's settings (its three);
remembered as `mixer_<category>`.

Since 2026-12-12 (the testers: the dispatcher at 300 % still lost under a
diesel; a voice above full scale only clips) the voices go up to 400 %,
and two more things keep them heard:

- **Ducking.** While someone is heard (a talk on the radio, the
  dispatcher, a voice nearby; not while he is on the air himself) every
  category but the voice chat's is lowered to a factor
  (`AudioEngine::set_ducking`): 40 % at first, down in 0.1 s, back in
  0.6 s. The mixer's last slider, "While someone talks ...", sets it
  (`mixer_voice_ducking`; 100 % leaves them as they are).
- **Each voice levelled** where it is heard (`audio::VoiceLeveler`,
  before the radio and its limiter): its RMS followed over a few hundred
  ms (up fast, down slowly) and brought to about 0.12, a quiet
  microphone raised up to 6 times, a loud one lowered to half, the
  pauses (below 0.004) leaving the gain as it is.

## Not yet

- **Route ambient sounds:** `ingame.sms` (what its `Variable1` is, is
  UNKNOWN); default signal and tower sounds from the `.trk`. (Weather and
  level crossing sounds came with `v0.2.0`, `world-objects.md`; the trains'
  sounds with roadmap step 2, above.)
- **With the cab:** a salon's own sound (`Interior ( SoundInt )`, all
  160 cars with a salon, `reverse/runtime-overview.md`). Named triggers
  are done (2026-11-04, `reverse/train-dll.md` §19).
- **Loudness:** done (2026-11-12): RTS's volume law; the distance fade
  since 2026-11-08 (the CONFIRMED items under "Volume, pitch and
  position").

## The cab sound (2026-11-01)

- The engine the player drives plays its cab script as a second sound
  object (owner: the player's train), next to its exterior sound.
- **CONFIRMED** (`0x44247C`): the cab script is the Engine block's
  `RTSCabinSound`, else its `Sound` (MSTS kept it there; the MaDaDev ED9M
  does so); the exterior one the Wagon block's `RTSExteriorSound`, else its
  `Sound`. Each is looked up in the block, not the whole file.
  Inside the 3-D cab it is heard at the driver's seat, outside at the car.
- Sound objects get the camera kind (`cab` inside the 3-D cab, `external`
  otherwise) for their streams' `CabCam` / `ExternalCam` activation.
- A legacy DLL's triggers (`SMSObject::Queue`, `PostTriggerCab` /
  `PostTriggerEng`) go to the cab and the exterior object; its
  `SMSObject` Var1..Var8 replace the engine variables 1..8 the keyboard
  driver would set.
- The player's other engines with a DLL (the ВЛ80Т's second section) keep
  their cab sound object too, silent (the passenger camera, no gain): what
  their DLLs post to it waits in its queue as in an RTS object that is off
  (`0x4A8284`), so when the engineer drives from there the loops started
  long before (fans, the compressor) go on. Until 2026-11-15 the object
  was made when he got there and that cab was nearly silent.
- **Loading:** clips decode on the render thread when first played; moving
  that to a worker comes with train sounds.

## Aux library sounds (2026-11-02)

- An `AuxLibrary` with `AuxLibrarySound ( file.sms )` (path relative to the
  .eng) has an SMS object of its own: what the library posts to it
  (`RTSGetObject(lib, AUXLIB, Sound)`) plays there, not in the cab script
  (Brakes.sms: КЛУБ / САУТ codes 120..3223, Usavp.sms: voice messages
  2000+). The host reports them per library (`CarOutput::aux_sound`).
- From the reference: `AuxLibrarySoundType` AMBIENT (no position), WAGON
  (at the car, with its variables, the default) or ROUTEFORWAGON (the
  route's SOUND first); `AuxLibrarySoundPosition` in the car;
  `AuxLibrarySoundExternal` fades with distance (else heard as at the
  listener); `AuxLibrarySoundOwnStack` keeps its own Var1..8 (else the
  engine's); `AuxLibrarySoundSingleWagon` plays only while the player is in
  that car.

- `openrts-train-check --triggers` prints every trigger a DLL posts, per
  car and SMS (ext, cab, aux n).

### Library sounds (CONFIRMED, 2026-11-05)

- **Made once,** when the engine's DLL is bound (`0x5026FC` → `0x56DC3C`):
  - a sound object of the kind `AuxLibrarySoundType` gives (`0x4D4B08`,
    `0x4AA540`): WAGON 5 (also when absent: group 7, else the first),
    AMBIENT 8, ROUTEFORWAGON 9, anything else 6;
  - put on the list of all sound objects (`0x44A9DC`) with its engine, its
    `AuxLibrarySoundPosition` and flags: 0x40 placed in the car (WAGON,
    ROUTEFORWAGON), 0x20 `External`, 0x100 `OwnStack`, 0x200
    `SingleWagon`.
- **Updated every frame whatever its train** (`0x44AB7C`):
  - its point is the car's place × the position; the distance from it to
    the camera opens and closes the group and drives the curves;
  - Var1..8 are the engine's DLL ones unless `OwnStack`;
  - the camera rules see the train (`car's train == 0x61D680`): in the cab
    or the salon, CabCam and PassengerCam groups need the car in the
    player's train, ExternalCam ones a car out of it; outside cameras
    ExternalCam groups only;
  - `SingleWagon`: only the player's current engine, any other stops;
  - the room: the current engine's libraries pass from their room to the
    listener's; others play at what passes to the open air.
- So a part cut off from the player's train keeps its libraries' sounds:
  `Usavp.sms` (`Activation ( ExternalCam () PassengerCam () CabCam () )`,
  200 m) speaks, `Brakes.sms` (`CabCam` only, `SingleWagon`) is silent.
- openRTS (`TrainView::update_aux_sounds`): the same for every train of the
  DLL host; the other trains take the external camera, as their exterior
  sounds. `SingleWagon` waits for the engineer in the cab car (RTS: the
  current engine, then the camera rules).
- openRTS, 2026-12-05: a `SingleWagon` library's sound out of its car,
  and the copy of its ЭПК whistle streams heard in the F3 view (codes 56,
  57, 106, 3956, 3957) out of that view, are held
  (`SoundInstance::hold`): stopped, the codes their group hears kept in
  its 96-entry queue for when it comes on again, as an inactive group's.
  They were dropped before: a whistle started in one view and released in
  the other went on for ever where it had started (testers, the ЭП20's
  БЛОК whistling in the F3 view, the cab silent).

## Rooms and sound proofing (2026-11-04)

Static analysis of `rts1.exe`, CONFIRMED unless marked: `0x44AB7C`,
`0x44B6B4`, `0x51434C`, `0x5143DC`, `0x513E8C`, `0x4D47A4`, `0x51CD88`,
`0x4A78A0`, `0x4A7764`. openRTS: `audio::InteriorAcoustics`,
`CabView::sound_transmission`, `TrainView::update_listener`.

### The data

The cab loader `0x51CD88` reads them; a salon's loader (`0x515434`) the
same way.
- **Rooms:** `InteriorAreas ( n InteriorArea ( name X1 Z1 X2 Z2 ... ) )`,
  68 bytes each.
- **Doors** (`InteriorDoors`, 120 bytes):
  - `Connects ( a b )` (`0x4D47A4`): EXTERIOR −1, EXT_WAG −2, INTERIOR −3,
    WAGON_BACK / WAGON_FRONT −4 / −5 (swapped for a turned car),
    INTERIORPASS −7, else a room's name (−6 and its index; an unknown name
    leaves 0);
  - `SoundProof ( closed open )` at `+104` / `+108`, default 1 / 1;
  - `Opened` (its presence) opens it from the start.
- **Windows** (`InteriorWindows`, 100 bytes): `SoundProof` at `+80` /
  `+84`, default 0 / 0. A window's room is the one its `Position` is in
  (`+92`, `0x51434C` at load); without a Position it has none.
- **Content:** 237 installed cab `.sd` files have `SoundProof`, 240 have
  `InteriorAreas`. The ChS4t has CABIN1, MACHINE and CABIN2; side doors
  0.5 / 0.9, the cab doors 0.6 / 0.9, the windows 0.5 / 0.8.

### The room of a point (`0x51434C`)

The last room whose rectangle holds the point, strictly: X1 < x < X2 and
Z2 < z < Z1 (RTS keeps X negated). A point outside every rectangle is in
no room.

### What passes from one room to another (`0x5143DC`)

- **The same room:** everything (1).
- **Through a door:** every door with a side in the room the sound is in
  (`0x513E8C`). Its share is closed + (open − closed) × how far its node
  has opened, or by its State without a node. That share is multiplied by
  what passes on from the door's other side to the listener's room.
- **The open air:** a door's other side is the open air when it is
  EXTERIOR, EXT_WAG or a car end. INTERIOR, INTERIORPASS and unknown names
  lead to room 0.
- **No loops:** a way enters no room it came through, nor the open air
  twice.
- **Windows:** towards the open air, the windows of the room the sound is in
  count too.
- **The result** is the best way.
- **ChS4t** (`openrts-train-check D:\Games\MDDRTS --cab ev_CHS4t-563
  ev_chs4t-563`): CABIN1 hears 0.50 of the outside shut, 0.80 with its
  windows open, 0.81 with everything open. MACHINE to CABIN1: 0.60.

### Where it is used (`0x44AB7C`, every frame)

- **The listener's room:** the player's position in the car
  (`pos_in_train`), in the cab or salon he is in.
- **Outside sounds:** every sound object plays at its group volume × what
  passes from the listener's room to the open air. That covers trains,
  `.ws` sources, crossings, the weather and library sounds.
- **A library sound placed in the locomotive** (`AuxLibrarySoundPosition`,
  flag 0x40 from `0x56DC3C`) is one of them and gets a second factor on
  top: what passes from its room to the listener's (1 in the same room) or,
  placed in no room, the outside share once more. CONFIRMED (group volume
  × outside share × this factor). Until 2026-12-25 this page had the
  rooms' share in place of the outside share: that is what openRTS does
  (below), not RTS.
- **The cab script** (`0x44B6B4`) is not one of these objects. It plays at
  its group volume while the player is in that locomotive.
  - Its `SoundSources ( n x y z volume … )` are points in the car; a turned
    cab turns them.
  - Each point counts with its volume × what passes from the listener's room
    to the point's room, and with its distance from the listener.
  - A stream with `Sources` plays at the loudest of its points, each through
    the stream's `Attenuation` over its distance.
- **The head out of a window** (camera mode 4): the cab script keeps
  playing only if its group has an `AllowStreamOnWindowCamera` stream, and
  then only those streams (`0x4A78A0`: object flag 0x200).
- **`Attenuation ( D1 D2 type )`** (`0x4A7764`):
  - type 1: 1 − 0.5 / D1 × d / D2 up to D2, then 0.5 / D1 × D2 / d;
  - type 2: D1 − d / D2, not below 0;
  - any other type: 0.5 × (2 − d / k) up to k, then 0.5 × k / d. Here k is
    50 m, or a fifth of the deactivation distance when that is below 250 m.

### openRTS

- **The listener:** `TrainView::update_listener` takes the camera's
  position in the engineer's cab or salon (openRTS choice; RTS takes the
  player's position, PROBABLY the same while he sits or walks). Doors and
  windows count as far as their nodes have opened (`CabView`).
- **The cab script's points** are taken as written: the listener is in the
  cab's own frame, where a turned cab's turn already is. Until 2026-11-18
  openRTS turned them once more, and a turned cab (the ЭД9М's rear one)
  heard its reverser, controller and switches from its back wall, muffled.
- **The share** goes to every car's sound, the library sounds, the world
  sounds, crossings and the weather. The cab script gets its sources and
  the window rule.
- **A library sound in a room of the engineer's car** plays at the rooms'
  share alone, without the outside share (openRTS, as it was built; RTS
  multiplies both). A valve or a КЛУБ in the listener's own cab is not
  muffled by its shut windows. The ЭД9М's head cab (outside share 0.50,
  the Brakes library in the cab's room): a stream of Volume 0.8 plays at
  −2.9 dB where RTS has −11.9 dB, one of 1.8 at 0 dB against −1.4 dB; from
  Volume 2 up (the КЛУБ's 3.0) both play in full. One placed in no room
  gets the outside share once (RTS: twice). Its place is the car's as
  written: the ЭД9М's rear head car has the library at +9.254 m with its
  cab turned to −9.6 m, so there it sounds from the far vestibule (0.125),
  in RTS too.
- **Checked live:** the capture report's `trains:` line gives `listener
  room <name> outside <share>`. In the ChS4t's cab it is CABIN1, 0.50.
- **Not traced:** where RTS's `pos_in_train` is while the head is out of the
  window. openRTS uses the eye, which is mostly outside the rooms.

## openRTS's own sounds, beyond RTS (2026-11-22)

Each has its checkbox in the sound settings (the launcher's and the
panel's General tab), all on by default (`viewer_state.hpp`,
`SoundExtras`).

- **The САВПЭ's speaker** (2026-12-21). openRTS's САВПЭ announcements
  heard through a loudspeaker (`audio/speaker_filter.hpp`, the
  announcer's `set_speaker`): "clean" as the files are; "car speaker"
  (the default) narrow (360-3400 Hz, the cone's honk at 1.7 kHz), a
  little overdriven, the mains hum and hiss; "worn out" narrower
  (520-2600 Hz), driven hard with one side clipping first, on a cheap
  weak amplifier with no ground (testers): its supply sags on the file's
  loudest parts (from its own 95th percentile, so on any file) and its
  rails come down, a peak past them is cut flat and punches through with a
  crackle; the mains buzz (the rectifier's 100 Hz spikes and a 50 Hz
  imbalance, out of the cone's band, louder as it draws) heard in the
  pauses too. A harder overload all along was tried and found too much.
  The cone
  rattling on the loud parts, a loose contact crackling and dropping the
  sound for 15-60 ms now and then. Each file keeps its level (at most
  4 times up) and length; a playback effect, the files are not changed.
  Chosen by three buttons under the checkboxes, or Esc → "Settings" →
  "Sound" → "САВПЭ speaker" (`sound_savpe_speaker`). An installed
  Usavp.dll's own sounds are not touched.
- **Rain and snow on the body inside.** In the cab or a salon of the
  player's train `rain_in.sms` / `snow_in.sms` play too (CabCam,
  PassengerCam: RTS never starts them for the weather), heard at the
  listener, by the dynamic weather's amount (`viewer_scene.cpp`,
  `update_weather_sound`).
- **Doppler.** A voice placed in space has its pitch times
  c / (c + v), v the speed its distance to the listener grows at, held
  within ±90 m/s (`AudioEngine::set_doppler`, `doppler_pitch`). Since
  2026-12-19 v comes from the simulation, not from the frames: the
  source's velocity (a car's heading times its speed, `SoundInputs::velocity`,
  `VoiceSink::set_velocity`; the wheel flats', squeal's and pantograph
  arcs' by their car) less the listener's (`AudioEngine::set_listener`'s
  third argument, `TrainView::listener_velocity`: the car the camera
  rides with — his car in the cab or a salon, the car view's (F3), the
  head of the train followed; standing for a free camera or a man on the
  ground), along the line between them. A camera following the train
  and swaying about it, or put a frame late, no longer shifts its
  sounds, and the frames' times change nothing (the trains run on the
  wall clock; the clock's speed ×2, ×10 moves only the time of day). A
  dead zone takes off what is left of a curve's angles between the cars
  and the couplers' slack: below 1 m/s none, from 3 m/s all of it, a
  smoothstep between (`doppler_dead_zone`), so the pitch never jumps at
  its edge. The result is smoothed over 0.1 s of the output's own clock
  (it stops while the output is paused); a new voice starts at its own
  value at once (its velocity and riding flag are given before its first
  set), and the smoothing starts over when the listener is put 30 m away
  or its velocity changes by 5 m/s at once (a camera switched,
  `reset_doppler`). A voice never given a velocity (a mod's sound on a
  car) has one from its own positions. `OPENRTS_DOPPLER_TRACE=1` prints
  the factors once a second (testers 2026-12-19: the sounds wavered
  heard from a camera at an almost steady distance). The listener is set
  where the camera is this frame before the trains' and the world's
  voices (`TrainView::update_sound`, `RouteScene`); the train the camera
  is in (its cab or a car) has no Doppler at all
  (`SoundInputs::with_listener`, `VoiceSink::set_with_listener`). Set a
  frame late, the listener was 0.5 m behind at 100 km/h, and the frames'
  times put a percent of pitch on the own train's voices by turns: the
  same horn or loop from the car's outside script, heard in the cab with
  the cab script's, went out of step with it, a flanger (testers
  2026-12-05).
- **Echo.** The voices placed in space go through a group and a small
  reverberation (`audio/src/echo_node.cpp`: four damped combs and two
  allpasses as in Freeverb, a pre-delay, the dry sound passing through).
  Its amount is how closed in the eye is: the share of the ways out above
  the horizon, past 6 m, that the world closes, from the same occlusion
  probe as the sky's light (`RouteScene::echo_amount`: none in the open,
  some under a platform's roof or in a cutting, all in a tunnel); only
  while the sky's light is measured (PBR stage 2). The cab's own sounds
  (heard at the listener) have none.
- **Brake squeal** (`viewer/src/train_extra_sounds.cpp`), where a car's
  own script has no stop sound of its own (a file named `...squeal...`
  or `...skrip...`: `DHsqueal` of the freight cars, `rw_` / `x_wagon_squeal`
  of the coaches, the ТУ6's `braking_squeal`, the ТЭМ2's `skrip`; a
  flange's squeal and the switches' `skrip_strelka` aside):
  - every car near the listener (four at most a train) with 0.5 atm or
    more in its brake cylinder squeals below 26 km/h, loudest at a few
    km/h; it catches and holds a second or three and drops out (more and
    longer the slower), steps now and then to another mode (±3–6 %),
    creeps up as it slows; the cars differ in pitch;
  - its clip: the ТУ6's `braking_squeal.wav` when installed, else
    `SOUND/x_uk_brakesqueal02a.wav` or `SOUND/squeal.wav`, its highs remade
    when loaded (an 11 kHz recording: a harmonic exciter over its top
    band, air following its loudness), its loudest stretch looped with a
    little grit; without any recording no squeal (a made one sounded
    cheap);
  - the stop's moan (`SOUND/OPENRTS/BRAKES/stop_moan.wav`, when there is
    one: openRTS ships none, a player's mod may lay one down in
    `MODS_OPENRTS/<mod>/SOUND/OPENRTS/BRAKES`) once, begun when the stop (speed over
    deceleration) is its length away, the squeal giving way under it; let
    go if the train runs on;
  - a quiet squeak from about 3 km/h to the stop (`stop_squeak.wav`, the
    same way).
- **Pantograph arcs** (2026-12-02 its checkbox; docs/electrification.md):
  the snap as an arc strikes and its buzz while it burns. Off: no arc is
  heard, those burning are cut off at once; the arcs are still seen.
- **Track retarders** (2026-12-12; `track.md`, "Track retarders"): where a
  retarder has no `Sound` of its own, the squeal of the cars braked in it
  and its release, from a mod's `SOUND/OPENRTS/RETARDER` (openRTS ships
  none). Off: silent; a retarder's own `Sound` plays either way.
