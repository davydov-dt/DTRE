--!strict
-- A file the plugin require()s (docs/mods-api.md §7, built 2026-12-18):
-- require("helpers") reads helpers.luau beside logic.luau, once; what it
-- returns is what require gives.

local helpers = {}

function helpers.kmh(metres_a_second: number): number
	return metres_a_second * 3.6
end

function helpers.ms(kmh: number): number
	return kmh / 3.6
end

function helpers.round(value: number, digits: number): number
	local scale = 10 ^ digits
	return math.floor(value * scale + 0.5) / scale
end

return helpers
