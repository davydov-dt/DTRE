--!strict
-- A car component: the door warning lamp. While any door of the car is open
-- (or still moving), a lamp on each side of the car blinks.
-- An example of the mods API (docs/mods-api.md, "Components"). Built
-- 2026-12-18: the component on the cars, its server part, Lit replicated
-- (stage 5); the engine's Doors read and the lamps' render.Light (stage 6).
-- Not yet: a node of the car's shape shown and hidden (Visual:Node, planned
-- with the renderer's own for mods), so the lamp is a light without glass.
--
-- The server decides, the client shows:
-- - on the server its Tick runs in the mods' slot (built) and reads only its
--   own car; with protocol v2's step 4 it moves into its train's island and
--   writes its own field at once. Today the write is a command applied in
--   phase 1 (its own class's field: no permission needed). It writes one
--   field, Lit: a state, never a "switched on", so a change lost on the way
--   cannot stick;
-- - Lit is replicated to the players near the car. On the client the same
--   file blinks two lights by Lit; nothing of the blinking goes over the
--   network.
-- Because the server's part touches nothing but its own car, it can run in
-- the train's own Luau VM once the trains step in parallel (protocol v2,
-- step 4) without a change.

COMPONENT.Label = "Лампа открытых дверей"
COMPONENT.Version = 1
COMPONENT.Relevance = "Near" -- sent to the players within the radius
COMPONENT.Radius = 1500 -- m
COMPONENT.NetRate = 5 -- at most 5 changes a second go out

COMPONENT.Fields = {
	-- The state the server decides; every player near sees it.
	Lit = { Default = false, Label = "Горит", Replicated = true },
	-- Where the lamp is: metres from the car's centre (x to the right side;
	-- the left lamp is mirrored). Set per car type in the stock rule, or in
	-- the editor's inspector.
	Offset = { Default = vector.create(1.45, 3.1, 0), Label = "Место лампы", Unit = "м" },
	Blink = { Default = 1.0, Label = "Частота мигания (0 — горит ровно)", Unit = "Гц", Min = 0, Max = 4 },
}

if SERVER then
	function COMPONENT:Tick(_dt: number)
		-- The car's doors: the engine's component, read only for a mod (a
		-- frozen table; nil on a car without doors). Open: a side's doors
		-- open. At a player Doors also lists each door, open from 0 (shut)
		-- to 1; the server keeps only the sides, so the server reads Open.
		local doors = self.Car:Get("Doors")
		local open = doors ~= nil and doors.Open
		if self.Lit ~= open then
			self.Lit = open -- marked changed, sent in the outputs phase
		end
	end
end

if CLIENT then
	local render = require("@openrts/render")

	function COMPONENT:Start()
		-- Not declared: plain variables of this client, never sent or saved.
		-- Offsets are local metres on the car: Luau's own float32 vector is
		-- enough there (world positions are Vectors, in doubles).
		self.Phase = 0
		local right = self.Offset
		local left = vector.create(-right.x, right.y, right.z)
		local function lamp(at: vector)
			-- an orange lamp's light on the car, moving with it
			return render.Light(self.Car, { Offset = at, Colour = vector.create(1, 0.55, 0.1), Range = 6, Intensity = 2, Enabled = false })
		end
		self.Lamps = { lamp(right), lamp(left) }
	end

	-- Every frame at the player's: the blink is for the eye only.
	function COMPONENT:Tick(dt: number)
		local on = self.Lit
		if on and self.Blink > 0 then
			self.Phase = (self.Phase + dt * self.Blink) % 1
			on = self.Phase < 0.5
		end
		for _, light in self.Lamps do
			light.Enabled = on
		end
	end

	-- Called for what arrived from the server too: start the blink lit.
	function COMPONENT:FieldChanged(name: string, _old: any)
		if name == "Lit" then
			self.Phase = 0
		end
	end

	function COMPONENT:Destroy()
		for _, light in self.Lamps do
			light:Destroy()
		end
	end
end
