--!strict
-- The station dispatcher's (ДСП's) automation for one station.
-- An example of the mods API (docs/mods-api.md), stages 2 and 3 (built
-- 2026-12-18); openrts.mods runs it ("station auto": its panel and its
-- button).
--
-- Every 2 s of game time it looks at the trains coming up to the station
-- and queues each one segment, as the dispatcher's «Собрать маршрут» does:
-- a passenger train onto the main track, a freight train onto a side track
-- (or the track the settings name). The interlocking checks the segment as
-- it checks a console's; a refusal and its reason go to the journal.
--
-- Where it runs: the server, in the inputs phase of the tick (the mods'
-- slot). It reads an immutable snapshot of the world as it was at the end
-- of the last tick and writes nothing directly: every route is a command
-- the interlocking applies in the infrastructure phase of the same tick,
-- checked for rights, staleness and conflicts (decided 2026-12-14). A
-- segment it queues shows in the snapshot from the next tick on.
--
-- Setting routes is the dispatcher's (ДСП's) work, not control: with the
-- permission "track" it is done for any train, players' trains too, through
-- the interlocking's API. The mod never touches a train's controls, so it
-- needs no control rights on any train.

local util = require("@openrts/util")
local track = require("@openrts/track")
local trains = require("@openrts/trains")
local players = require("@openrts/players")
local ui = require("@openrts/ui")

local settings = MOD.Settings
local enabled: boolean = settings.Enabled
local last_line = "Пока ничего не задано"

-- Trains told once that no route fits, so the journal is not flooded.
local warned: { [number]: boolean } = {}

-- A train is freight when most of its cars are freight cars.
local function is_freight(train: Train): boolean
	local freight, all = 0, 0
	for _, car in train:Cars() do
		all += 1
		if car.Kind == "freight" then
			freight += 1
		end
	end
	return freight * 2 > all
end

-- The train has a segment at our station queued or set already.
local function has_segment_here(train: Train): boolean
	for _, segment in train:Segments() do
		if segment.Route.Station == settings.Station and segment.State ~= "passed" then
			return true
		end
	end
	return false
end

-- The route to take among those track.Next gives, nearest first.
local function choose(train: Train, choices: { RouteChoice }): RouteChoice?
	local freight = is_freight(train)
	for _, choice in choices do
		local route = choice.Route
		if route.Station ~= settings.Station or choice.WrongTrack then
			continue
		end
		if not freight then
			if choice.MainTrack then
				return choice
			end
		elseif settings.FreightTrack ~= "" then
			if string.find(route.Name, settings.FreightTrack, 1, true) then
				return choice
			end
		elseif not choice.MainTrack then
			return choice
		end
	end
	return nil
end

-- The dispatchers' panels (forms) open now.
local panels: { [Player]: Form } = {}

local function show_state()
	for _, form in panels do
		form.Model.Enabled = enabled
		form.Model.Last = last_line
	end
end

local function say(line: string)
	last_line = line
	util.Log.Info(line)
	show_state()
end

local function look()
	if not enabled then
		return
	end
	for _, train in trains.All() do
		-- Standing cars nobody drives get no routes.
		if train.Kind == "static" or train.Kind == "loose" then
			continue
		end
		if has_segment_here(train) then
			continue
		end
		local choices = track.Next(train)
		local first = choices[1]
		if not first or first.Route.Station ~= settings.Station or first.Distance > settings.Distance then
			continue
		end
		local choice = choose(train, choices)
		if not choice then
			if not warned[train.Number] then
				warned[train.Number] = true
				util.Log.Warn(`Поезд {train.Number}: на станцию {settings.Station} не нашлось подходящего маршрута`)
			end
			continue
		end
		local command = track.QueueSegment(train, choice.Route, {
			Back = choice.Back,
			Rear = choice.Rear,
			Priority = if is_freight(train) then 1 else 2,
		})
		-- The answer comes at the next tick's mods' slot.
		command.Finished:Connect(function(ok: boolean, reason: string?, refusal: Refusal?)
			if ok then
				say(`Поезд {train.Number}: маршрут «{choice.Route.Name}» поставлен в очередь`)
			elseif refusal == "stale" then
				-- The train coupled, was cut or its segment changed after the
				-- snapshot we looked at: the next look decides on the new one.
				return
			else
				-- "conflict": a dispatcher (or a mod before us) did something
				-- else with it this tick, and people come first; "rule": the
				-- interlocking's own reason, as a console gets it.
				say(`Поезд {train.Number}: маршрут «{choice.Route.Name}» не принят: {reason or "без причины"}`)
			end
		end)
	end
end

util.Every(2, look)

-- A dispatcher who cancels our segment wins; we only say so.
track.SegmentChanged:Connect(function(segment: Segment)
	if segment.Route.Station == settings.Station and segment.State == "cancelled" then
		say(`Маршрут «{segment.Route.Name}» поезда {segment.Train.Number} отменён`)
	end
end)

trains.Removed:Connect(function(train: Train)
	warned[train.Number] = nil
end)

-- A panel at every dispatcher: the state and a button to turn it off and on.
-- The document lies in client/ui/ and comes to the player with the mod's
-- download; the panel needs no client script. `enabled` and the forms are
-- the mod's own, not the simulation's: they change at once.
local function open_panel(player: Player)
	if player.Role ~= "dispatcher" or panels[player] then
		return
	end
	local form, why = ui.ShowTo(player, "ui/panel.rml", {
		Station = settings.Station,
		Enabled = enabled,
		Last = last_line,
	}, { Title = `Автоматика станции {settings.Station}` })
	if not form then
		-- An older openRTS, or 32 forms open at him: he goes without it.
		util.Log.Info(`панель не открыта у {player.Nick}: {why}`)
		return
	end
	panels[player] = form
	form.OnEvent:Connect(function(name: string, _values, _value)
		-- A form's events come from a player: check who sends them.
		if name == "toggle" and player.Role == "dispatcher" then
			enabled = not enabled
			say(if enabled
				then `Автоматика станции {settings.Station} включена ({player.Nick})`
				else `Автоматика станции {settings.Station} выключена ({player.Nick})`)
		end
	end)
	form.Closed:Connect(function()
		panels[player] = nil
	end)
end

players.Joined:Connect(open_panel)
players.RoleChanged:Connect(function(player: Player, _old)
	open_panel(player)
end)
for _, player in players.All() do
	open_panel(player)
end
