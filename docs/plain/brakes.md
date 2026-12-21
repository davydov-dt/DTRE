# Brakes and pneumatics

## How a real train brakes

A **brake pipe** runs along the whole train: a pipe with air, joined
between the cars by hoses. While its pressure is normal, the brakes are
released.

- The driver lowers the pressure in the pipe with the **driver's brake
  valve**.
- Each car's **distributor** feels that and lets air from its **auxiliary
  reservoir** into its **brake cylinder**. The cylinder presses the shoes
  against the wheels.
- To release, the driver raises the pressure in the pipe, and the
  cylinders let their air out.

The air does not travel along the pipe at once. In a long freight train
the tail starts braking later than the head and releases longer. So a
freight train has to be driven ahead of time. Passenger trains also
brake with the **EP brake**: an electric signal to every car at once.

## Three air models in openRTS

| Model | What it is | By default |
|---|---|---|
| **As in RTS** | RTS's air model and the couplings from the train's files | off |
| **openRTS's air** | the brake pipe from car to car, real 483, 292 and 305 distributors, the 395 valve; the gauges show this air | **on** |
| **Pneumatics (not ready)** | every chamber, valve and piston of the devices computed from its parts | off, for trying out only |

The third model is the start of openRTS's new brakes. Its numbers are
still being tuned: it is for trying, not for driving. It is found in the
"Train" window ("Pneumatics (not ready)") and on the server ("Its trains'
pneumatics of parts (not ready)").

## Where it is set

Esc → "Settings" → "Brakes" (the same in the start menu, "Settings" →
"Brakes"):

- **"Set of settings":** "openRTS (recommended)": openRTS's brakes, the
  air, the valves and the gauges as the real ones; "As in RTS": all as in
  RTS; "Own": when you changed something yourself.
- **"openRTS's air":** on or off.
- **"Trains with DLLs":** whose driver's brake valve trains with DLLs
  use: "openRTS's valve", "The DLL's valve" (as the train's DLL works it)
  or "RTS's air".
- **"Coupler model":** "openRTS (СА-3, Ш-1-ТМ)" or "Standard (RTS)".
- **"Passenger cars' draft gear":** "As in the files", "Р-2П
  (experimental)", "Р-5П (experimental)".
- The button with all the brake settings opens the rest: the brakes'
  condition, the shoes' force, ending an overcharge, the rails (dry, wet,
  snow, ice, leaves, or by the weather) and more.

## The brakes' condition

The condition goes from 1 ("due for a major overhaul") to 10 ("new from
the works"), 6 ("in service") by default. The worse the condition:

- the bigger the leaks from the pipe and the reservoirs;
- the lower the pressure at the train's tail (in a long train about
  0.4 atm below the locomotive's at 1, about 0.13 at 6);
- the slower and less evenly the distributors act.

With openRTS's couplers the condition also sets the couplers' wear: with
a poor condition and rough driving a coupling can break.

## Shoes

There are cast-iron and composite shoes, and disc brakes (and wooden
shoes, as a joke: they smoulder and burn). Their friction depends on the
speed and on how hard the shoe is pressed. Shoes get wet in the rain,
heat up in long braking and wear out. Worn shoes can be changed in the
car menu or on the whole train at once.

## The car menu

Leave the cab, go to a coupling or a bogie, point at it and press Num3
(in the openRTS layout: E or "`"). The car menu also opens with a right
click on a car in the F5 window.

- **At a coupling:** uncouple, close or open the end cocks, part or join
  the brake hoses and the EP brake's hoses.
- **At a bogie:** put a chock under a wheel, apply the hand brake, open
  the release valve, close the emergency valve, change the shoes.
- **The distributor's modes** (with openRTS's air): on a freight 483,
  empty, medium or loaded, and plain or mountain; on a passenger 292,
  the plug's position: К (short train), Д (long), УВ (accelerator off).
- **The pipe's continuity test:** open the end cock for 10 s on the last
  car. The same is a button in the "Train" window.

## Where the pressures are shown

- **F5:** every car: the pressure in the brake pipe, the auxiliary
  reservoir and the brake cylinder, the hand brake, sliding, slipping,
  the shoes' state (wet, burning). The train's total at the bottom.
- **Shift+F5:** the train as a whole and its brake force per 100 t of
  weight. A freight train needs at least 33 tf per 100 t.
- **The pneumatics inspector** (for the "Pneumatics (not ready)" model):
  F5, right click on a car → "Pneumatics inspector (the air of parts)". A diagram of the
  chambers with their pressures, arrows of the air's flow, pistons and
  forces, graphs.
- **The speed recorder's tape** (Ctrl+Num5) writes openRTS's brake log
  beside it: the valves and the pressures car by car.

## Its own КЛУБ, САУТ and САВПЭ

openRTS can run the КЛУБ-У, the САУТ and the 3СЛ-2М speed recorder
itself, instead of the train's brake library. openRTS's САВПЭ announces
the stops by the train's place and is chosen by default; its timetable
is made right in the game, in the "Train" window.

## More

- [The train](../train.md): physics, brakes, the car menu, shoes.
- [Component pneumatics](../pneumatics.md): the model "of parts" and the
  inspector.
- [Replacing Brakes.dll](../brakes-dll-replacement.md): openRTS's own
  КЛУБ, САУТ and devices.
- [openRTS's САВПЭ](../savpe.md).
