--!strict
-- The network events of station_stats, declared on both sides (shared/
-- loads on the server and at every player). Another mod reaches them by
--     require("@station_stats/shared/events")
-- when station_stats is among its dependencies (the window of
-- station_board does). net is built (stage 2, 2026-12-18; docs/mods-api.md,
-- "net").
--
-- An event's name is the mod's own: "update" here is
-- "station_stats/update" on the wire, so mods never clash.

local net = require("@openrts/net")

return {
	-- The server → the players: the whole summary. Unreliable: only the
	-- latest one matters, an older one still on its way is dropped.
	Update = net.Event("update", { Unreliable = true, MaxSize = 32768 }),

	-- A player → the server: "send me the summary now". The server takes one
	-- a second from each player at most; more are dropped before the handler.
	Request = net.Event("request", { MaxRate = 1 }),
}
