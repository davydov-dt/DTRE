--!strict
-- A minimal train plugin: the logic of a simple DC electric locomotive.
-- An example of the PLANNED API (docs/mods-api.md, "Train plugins";
-- stage 5 of docs/scripting.md); nothing runs yet.
--
-- Named in the .eng: EngExtended ( ORTSTrainPlugin ( "logic.luau" ) )
--
-- The context is ts.h's in Luau (docs/roadmap.md, "Lua plugins"):
--   Cab     the cab's controls and displays, by the .sd's names
--   Engine  what the plugin gives the physics this step (force, air, ...)
--   Loco    what the locomotive reads (speed, pressures, the line)
--   Train   the train wires, shared with the other cars' plugins
--   Sound, ShowMessage, Param, Debug
-- Most of it maps onto the native plugins' C ABI that exists
-- (include/openrts/plugin/train_plugin.h); docs/mods-api.md lists which.
--
-- Where it runs: on the server (it computes every train; the crew's
-- clients send their hands), inside the train's island in the trains' phase
-- of the tick; from step 4 in the train's own Luau VM. It is the island's
-- own code: it writes Engine, the cab's displays and the train's wires at
-- once. It sees its car and its train, nothing else of the world but what
-- Track gives from the tick's snapshot.
--
-- Who may move a control is the train's business, not the plugin's: a crew
-- member's hand reaches OnSwitchRequest only when he has the control right
-- on that control's equipment (docs/mods-api.md, "A train's owner, crew,
-- authority and control rights"). The plugin only says whether the
-- locomotive lets it move.
--
-- The control names (C_MAIN, C_REVERSER, K_GV, K_PANTO, AMMETER, L_GV) and
-- the sound triggers are this example's: use the ones your cab's .sd and
-- .sms give.

local NOTCHES = 16
local MAX_FORCE = Param("MaxForce", 250000) -- N, from the .eng's EngineParameters
local FULL_FORCE_UP_TO = 40 / 3.6 -- m/s: full force up to 40 km/h, then as 1/v
local LIMIT = 100 / 3.6 -- m/s: the design speed

local overspeed = false

function OnInit()
	-- A cold locomotive: the main switch open, the pantograph down.
	Cab:SetSwitch("K_GV", 0)
	Cab:SetSwitch("K_PANTO", 0)
end

-- A crew member asks to move a control; false refuses (ts.h's CanSwitch).
function OnSwitchRequest(name: string, _from: number, to: number): boolean
	if name == "C_REVERSER" then
		return math.abs(Loco.Speed) < 0.1 -- the reverser moves only standing
	end
	if name == "K_GV" and to == 1 then
		return Cab:Switch("C_MAIN") == 0 -- the main switch closes at notch 0 only
	end
	return true
end

-- A control got to its new state (ts.h's Switched).
function OnSwitched(name: string, _previous: number)
	if name == "K_GV" then
		Sound:Post(if Cab:Switch("K_GV") == 1 then 20 else 21, true) -- in the cab
	end
end

function OnStep(_dt: number)
	local raised = Cab:Switch("K_PANTO") == 1
	local powered = raised and Cab:Switch("K_GV") == 1 and Loco.LineVoltage > 2000
	local notch = Cab:Switch("C_MAIN") -- 0 .. NOTCHES
	local reverse = Cab:Switch("C_REVERSER") -- -1, 0, 1

	Engine.Pantographs = if raised then 0x1 else 0 -- bit 0: pantograph 1
	Engine.MainSwitch = if powered then 1 else 0

	local force = 0
	if powered and reverse ~= 0 then
		local v = math.max(math.abs(Loco.Speed), FULL_FORCE_UP_TO)
		force = MAX_FORCE * (notch / NOTCHES) * FULL_FORCE_UP_TO / v
	end
	Engine.Force = force * reverse

	-- An illustrative ammeter and the main switch's lamp.
	Cab:Display("AMMETER").Value = force / 1000 * 2
	Cab:Display("L_GV").State = if powered then 0 else 1 -- lit while the switch is open

	-- Train wire 1: this section's notch, for the other sections' plugins.
	Train:SetWire(1, if powered then notch * reverse else 0)

	if Loco.Speed > LIMIT and not overspeed then
		overspeed = true
		ShowMessage("Превышение конструкционной скорости!") -- to the train's crew
	elseif Loco.Speed < LIMIT - 1 then
		overspeed = false
	end
	Debug("Сила тяги, кН", force / 1000) -- a live value in the "Scripts" window
end

-- A saved game and a hot reload keep what the module needs.
function OnSave(): any
	return { Overspeed = overspeed }
end

function OnLoad(data: any)
	overspeed = type(data) == "table" and data.Overspeed == true
end
