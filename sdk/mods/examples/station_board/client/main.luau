--!strict
-- The window with the stations' statistics station_stats sends.
-- An example of the mods API (docs/mods-api.md), stage 3 (built
-- 2026-12-18); openrts.mods runs it with station_stats.
--
-- Where it runs: the player's client, in its own Luau state. It sees what
-- the server sends and draws it; it changes nothing in the world. To get
-- the summary at once it asks the server through net, the only way a
-- client speaks to the server.

local ui = require("@openrts/ui")
local input = require("@openrts/input")
local events = require("@station_stats/shared/events")

-- The document opens hidden; its model is a Luau table the document binds
-- ({{Since}}, data-for over Stations). Writing doc.Model.X redraws only
-- what X shows.
local doc = ui.Open("ui/stats.rml", {
	Model = {
		Since = "",
		Updated = "",
		Stations = {},
		Empty = true,
	},
	Visible = false,
})

-- What the server sends is checked too: a client trusts nobody's shapes.
events.Update.OnClient:Connect(function(view: any)
	if type(view) ~= "table" or type(view.Stations) ~= "table" then
		return
	end
	doc.Model.Since = if type(view.Since) == "string" then view.Since else ""
	doc.Model.Stations = view.Stations
	doc.Model.Empty = #view.Stations == 0
	doc.Model.Updated = os.date("%H:%M:%S") -- the computer's clock: when it came
end)

doc:On("refresh", function(_event)
	events.Request:FireServer()
end)

doc:On("close", function(_event)
	doc:Hide()
end)

-- A key of the mod's own: it is listed in the game's key settings with this
-- label, and the player may give it another key there.
input.Bind("toggle", "Ctrl+Shift+I", tr("board.key"), function()
	if doc.Visible then
		doc:Hide()
	else
		doc:Show()
		events.Request:FireServer()
	end
end)
