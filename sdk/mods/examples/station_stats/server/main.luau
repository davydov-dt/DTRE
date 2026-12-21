--!strict
-- What the stations did: trains that stopped at their platforms, how long
-- they stood, what was loaded and unloaded there, by cargo.
-- Stage 2's example of the mods API (docs/mods-api.md): it runs since
-- 2026-12-18; the cargo counts wait for trains.CargoChanged (planned).
--
-- - The players get the summary through net (shared/events.luau): every
--   10 s when it changed, at once when they join or ask.
-- - It is kept in the saved game (storage.Save), so a restart from the
--   autosave goes on counting.
-- - For an event's site it writes stats.json and stations.csv into the
--   server's folder of the mod every 30 s when they changed (storage.Server).
--   The site's proxy reads those files; a mod has no HTTP of its own.
--
-- It only reads the world and listens to events: no commands, so it needs
-- no permission but "files". What it reads is the snapshot of the previous
-- tick; what it writes (its tables, storage, net events) is its own, not
-- the simulation's, so that is written at once (docs/mods-api.md, "What a
-- mod reads and how it writes").

local util = require("@openrts/util")
local time = require("@openrts/time")
local trains = require("@openrts/trains")
local track = require("@openrts/track")
local players = require("@openrts/players")
local storage = require("@openrts/storage")
local events = require("../shared/events")

type CargoCount = { Loaded: number, Unloaded: number } -- kg
type StationCount = {
	Arrivals: number,
	Departures: number,
	Dwell: number, -- s, all stops together
	Loaded: number, -- kg
	Unloaded: number, -- kg
	Cargo: { [string]: CargoCount },
}
type Stats = { Since: string, Stations: { [string]: StationCount } }

local stats: Stats = storage.Save:Get("stats") or {
	Since = os.date("%Y-%m-%d %H:%M"),
	Stations = {},
}

local changed_for_players = false
local changed_for_files = false

local function touched()
	changed_for_players = true
	changed_for_files = true
end

local function station(name: string): StationCount
	local s = stats.Stations[name]
	if not s then
		s = { Arrivals = 0, Departures = 0, Dwell = 0, Loaded = 0, Unloaded = 0, Cargo = {} }
		stats.Stations[name] = s
	end
	return s
end

-- Stops at platforms. Events come in the mods' slot of the tick after the
-- one in which the train stopped or started, in the order they happened.
-- Trains are kept by their handles (a train's number is its lasting id).
local stops: { [Train]: { Station: string, At: number } } = {}

trains.Stopped:Connect(function(train: Train)
	if train.Kind == "static" or train.Kind == "loose" then
		return
	end
	local platform = train:Platform()
	if not platform then
		return
	end
	station(platform.Station).Arrivals += 1
	stops[train] = { Station = platform.Station, At = time.Now() }
	touched()
end)

trains.Started:Connect(function(train: Train)
	local stop = stops[train]
	if not stop then
		return
	end
	stops[train] = nil
	local s = station(stop.Station)
	s.Departures += 1
	s.Dwell += time.Now() - stop.At
	touched()
end)

trains.Removed:Connect(function(train: Train)
	stops[train] = nil
end)

-- Loading and unloading: a car's loads before and after, by cargo.
local function by_cargo(loads: { Load }): { [string]: number }
	local out = {}
	for _, load in loads do
		out[load.Cargo] = (out[load.Cargo] or 0) + load.Mass
	end
	return out
end

trains.CargoChanged:Connect(function(car: Car, before: { Load }, after: { Load }, _player: Player?)
	local name = car.Place and track.StationAt(car.Place)
	if not name then
		return -- a car loaded out of any station: not a station's work
	end
	local s = station(name)
	local was, now = by_cargo(before), by_cargo(after)
	local kinds = {}
	for cargo in was do kinds[cargo] = true end
	for cargo in now do kinds[cargo] = true end
	for cargo in kinds do
		local delta = (now[cargo] or 0) - (was[cargo] or 0)
		if delta == 0 then
			continue
		end
		local c = s.Cargo[cargo] or { Loaded = 0, Unloaded = 0 }
		s.Cargo[cargo] = c
		if delta > 0 then
			c.Loaded += delta
			s.Loaded += delta
		else
			c.Unloaded -= delta
			s.Unloaded -= delta
		end
	end
	touched()
end)

-- The summary the players and the site get: lists sorted by name (a
-- document's data-for walks a list), tonnes and minutes rounded.
local function round(x: number, digits: number): number
	local k = 10 ^ digits
	return math.round(x * k) / k
end

local function summary()
	local list = {}
	for name, s in stats.Stations do
		local cargo = {}
		for cargo_name, c in s.Cargo do
			table.insert(cargo, { Name = cargo_name, Loaded = round(c.Loaded / 1000, 1), Unloaded = round(c.Unloaded / 1000, 1) })
		end
		table.sort(cargo, function(a, b) return a.Name < b.Name end)
		table.insert(list, {
			Name = name,
			Arrivals = s.Arrivals,
			Departures = s.Departures,
			AverageDwell = if s.Departures > 0 then round(s.Dwell / s.Departures / 60, 1) else 0,
			Loaded = round(s.Loaded / 1000, 1),
			Unloaded = round(s.Unloaded / 1000, 1),
			Cargo = cargo,
		})
	end
	table.sort(list, function(a, b) return a.Name < b.Name end)
	return { Since = stats.Since, Stations = list }
end

-- To the players.
util.Every(10, function()
	if changed_for_players then
		changed_for_players = false
		events.Update:FireAll(summary())
	end
end)

players.Joined:Connect(function(player: Player)
	events.Update:FireClient(player, summary())
end)

-- Anything a client sends is checked: here there is nothing to check but
-- the rate, which MaxRate on the event keeps already.
events.Request.OnServer:Connect(function(player: Player)
	events.Update:FireClient(player, summary())
end)

-- To the saved game and to the files.
local function number_text(x: number): string
	-- decimal commas, as a Russian spreadsheet takes them
	return (string.gsub(string.format("%.1f", x), "%.", ","))
end

local function csv(view): string
	local lines = { "\u{FEFF}Станция;Прибыло;Отправлено;Средняя стоянка, мин;Погружено, т;Выгружено, т" }
	for _, s in view.Stations do
		table.insert(lines, table.concat({
			s.Name, tostring(s.Arrivals), tostring(s.Departures),
			number_text(s.AverageDwell), number_text(s.Loaded), number_text(s.Unloaded),
		}, ";"))
	end
	return table.concat(lines, "\r\n") .. "\r\n"
end

local function save()
	if not changed_for_files then
		return
	end
	changed_for_files = false
	storage.Save:Set("stats", stats)
	local view = summary()
	storage.Server:Write("stats.json", util.Json5.Encode(view, { Json = true, Indent = true }))
	storage.Server:Write("stations.csv", csv(view))
end

util.Every(30, save)
MOD.Unloading:Connect(save)
