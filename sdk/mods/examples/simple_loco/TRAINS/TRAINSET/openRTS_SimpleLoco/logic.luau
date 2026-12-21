--!strict
-- A train plugin in Luau (docs/mods-api.md §7, built 2026-12-18): the
-- logic of a TEACHING electric locomotive. Nothing here is a model of a
-- real one: the force is a fixed number a notch, the brake a handle of two
-- places that feeds or vents the pipe, the compressor a fixed rate. A real
-- locomotive's logic is its author's work; this file shows the API.
--
-- How it is named: a locomotive's .eng says
--     EngExtended ( ORTSTrainPlugin ( "logic.luau" ) )
-- for a file beside the .eng. This mod brings only the plugin (in
-- TRAINS/TRAINSET/openRTS_SimpleLoco) and changes no train. To try it,
-- copy a locomotive into a folder of your own (never change one that
-- exists), name the plugin in the copy's .eng by its path from there,
--     EngExtended ( ORTSTrainPlugin ( "../openRTS_SimpleLoco/logic.luau" ) )
-- and put its cab's names (its .sd's Switch and Display names) in NAMES.
--
-- It runs in the openRTS that drives the locomotive (single player, a
-- train the player's own openRTS runs); on the server later. Its globals:
--   Cab     the cab's controls and displays, by the .sd's names
--   Engine  what it gives the physics; kept from step to step
--   Loco    what the locomotive reads (speed, pressures, the line), read only
--   Train   the train wires: Train:Wire(n), Train:SetWire(n, value)
--   Sound:Post, ShowMessage, Param, Debug, print, require, StepRate
-- An error stops it: the keyboard drives the locomotive from then, and the
-- "Scripts" window says why. Saving the file reads it anew while driving.

local helpers = require("helpers") -- helpers.luau beside this file

-- The cab's names: yours go here.
local NAMES = {
	Main = "C_MAIN", -- the controller: notches 0..N
	Reverser = "C_REVERSER", -- 0 back, 1 neutral, 2 forward
	MainSwitch = "K_GV", -- the main switch: 0 open, 1 closed
	Pantograph = "K_PANTO", -- 0 down, 1 up
	Brake = "C_BRAKE", -- the teaching brake: 0 release, 1 brake
	Ammeter = "AMMETER",
	MainSwitchLamp = "L_GV",
}

local FORCE_A_NOTCH = Param("TeachingForce", 10000) -- N a notch: a fixed number, not a traction curve
local WARN_AT = helpers.ms(100) -- m/s: the speed it warns at

local overspeed = false
local closings = 0 -- the main switch closed so many times (kept in a saved game)

function OnInit()
	-- A cold locomotive: the main switch open, the pantograph down.
	Cab:SetSwitch(NAMES.MainSwitch, 0)
	Cab:SetSwitch(NAMES.Pantograph, 0)
end

-- A hand asks to move a control; false refuses it (the DLLs' CanSwitch).
function OnSwitchRequest(name: string, _from: number, to: number): boolean
	if name == NAMES.Reverser then
		return math.abs(Loco.Speed) < 0.1 -- only standing
	end
	if name == NAMES.MainSwitch and to == 1 then
		return Cab:Switch(NAMES.Main) == 0 -- it closes at notch 0 only
	end
	return true
end

-- A control got to its new place (the DLLs' Switched).
function OnSwitched(name: string, _previous: number)
	if name == NAMES.MainSwitch and Cab:Switch(name) == 1 then
		closings += 1
		Sound:Post(20, true) -- a trigger of the cab's .sms: use your own
	end
end

function OnStep(_dt: number)
	local raised = Cab:Switch(NAMES.Pantograph) == 1
	local powered = raised and Cab:Switch(NAMES.MainSwitch) == 1
	local notch = Cab:Switch(NAMES.Main)
	local direction = Cab:Switch(NAMES.Reverser) - 1 -- -1, 0, 1

	Engine.Pantographs = if raised then 1 else 0 -- bit 0: pantograph 1
	Engine.MainSwitch = powered
	Engine.Force = if powered then notch * FORCE_A_NOTCH * direction else 0

	-- The teaching brake: the pipe to 5 atm, or down to 3.5. openRTS's air
	-- (the game's brakes setting, realistic) takes the pressure the valve
	-- holds, Engine.Equalising, as it takes a DLL's; RTS's air takes the
	-- rate, Engine.TrainPipeRate. Giving both works under either.
	if Cab:Switch(NAMES.Brake) == 1 then
		Engine.Equalising = 3.5
		Engine.TrainPipeRate = if Loco.BrakePipe > 3.5 then -0.3 else 0
	else
		Engine.Equalising = 5.0
		Engine.TrainPipeRate = if Loco.BrakePipe < 5.0 then 0.5 else 0
	end
	-- The teaching compressor: a fixed rate up to 8 atm while powered.
	Engine.MainReservoirRate = if powered and Loco.MainReservoir < 8 then 0.05 else 0

	Cab:Display(NAMES.Ammeter).Value = math.abs(Engine.Force) / 100 -- "amperes", for the eye only
	Cab:Display(NAMES.MainSwitchLamp).State = if powered then 0 else 1 -- lit while it is open

	-- Train wire 1: this section's notch, for other sections' plugins.
	Train:SetWire(1, if powered then notch * direction else 0)

	if Loco.Speed > WARN_AT and not overspeed then
		overspeed = true
		ShowMessage("Учебный локомотив: скорость выше 100 км/ч")
	elseif Loco.Speed < WARN_AT - 1 then
		overspeed = false
	end
	Debug("Сила тяги, кН", Engine.Force / 1000)
	Debug("Скорость, км/ч", helpers.round(helpers.kmh(Loco.Speed), 1))
	Debug("ГВ включался, раз", closings)
end

-- A saved game and a new read of this file keep what it counts.
function OnSave(): any
	return { Closings = closings, Overspeed = overspeed }
end

function OnLoad(data: any)
	if type(data) == "table" then
		closings = tonumber(data.Closings) or 0
		overspeed = data.Overspeed == true
	end
end
