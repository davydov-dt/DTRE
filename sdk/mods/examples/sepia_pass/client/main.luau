--!strict
-- The picture as an old photograph: sepia and darker edges.
-- An example of the mods API (docs/mods-api.md §1.17, built 2026-12-18).
--
-- Where it runs: the player's client. The pass itself is
-- shaders/sepia.wgsl: only the body of mod_shade, the game writes the
-- rest. It is checked when loaded; one that fails leaves pass.Error and
-- draws nothing, and the mod runs on.

local util = require("@openrts/util")
local render = require("@openrts/render")

local pass = render.PostEffect("Shader", {
	Shader = "shaders/sepia.wgsl",
	Params = { MOD.Settings.Strength },
})
if pass.Error then
	util.Log.Warn("sepia_pass: " .. pass.Error)
end

-- The player moves the setting: the pass takes it in the next frame.
MOD.SettingsChanged:Connect(function(name: string)
	if name == "Strength" then
		pass.Params = { MOD.Settings.Strength }
	end
end)
