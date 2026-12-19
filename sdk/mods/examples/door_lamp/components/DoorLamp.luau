--!strict
-- A car component: the door warning lamp. While any door of the car is open
-- (or still moving), a lamp on each side of the car blinks.
-- An example of the PLANNED mods API (docs/mods-api.md, "Components");
-- nothing runs yet.
--
-- The server decides, the client shows:
-- - on the server the component lives in the car's train (its island). Its
--   Tick runs in the trains' phase of the tick, after the car's modules,
--   and reads only its own car. It is the island's own code, so it writes
--   its own field at once (a server mod's slot would make a command of it).
--   It writes one field, Lit: a state, never a "switched on", so a change
--   lost on the way cannot stick;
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
	-- A node of the car's shape drawn only while the lamp is lit (its glass);
	-- empty: the shape has none.
	Node = { Default = "", Label = "Узел модели со стеклом лампы" },
}

if SERVER then
	function COMPONENT:Tick(_dt: number)
		-- The car's doors: the engine's component (C++ CarDoors), read only
		-- for a mod. Each door is open from 0 (shut) to 1. The list is walked,
		-- never indexed: a door's place in the shape is not in the API.
		local doors = self.Car:Get("Doors")
		local open = false
		if doors then
			for _, door in doors.Doors do
				if door.Open > 0.01 then
					open = true
					break
				end
			end
		end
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
		if self.Node ~= "" then
			self.Car.Visual:Node(self.Node).Visible = on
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
