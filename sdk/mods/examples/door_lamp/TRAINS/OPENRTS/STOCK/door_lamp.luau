--!strict
-- A stock rule (docs/scripting.md, "Stock rules") that puts the door lamp
-- of this mod on cars as they load. The `components` list it appends to is
-- built (2026-12-18, docs/mods-api.md §6.4): each entry a type's name, or
-- { Type = "door_lamp/DoorLamp", Blink = 2 } with fields, or
-- { Type = "...", Remove = true }.
--
-- Rules run in their files' names' order, each seeing what the one before
-- set, so add to the list, never replace it.
--
-- This is the pack level, the first and most general of the four a car's
-- components come from (decided 2026-12-14). The car's own .wag, its
-- consist and the car itself (by its WagonId) come after and override it:
-- a car type that has a lamp of its own can remove this one in its .wag.

function car(c)
	if c.type == "passenger" then
		c.components = c.components or {}
		table.insert(c.components, "door_lamp/DoorLamp")
	end
end
