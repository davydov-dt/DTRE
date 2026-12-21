--!strict
-- The server's side: each tick (time.Step) it looks at the hour; a new hour
-- is told, and the clock's pace is asked for by a command (time.SetSpeed),
-- applied in the tick's first phase. A person's change in the same tick
-- wins (the command is refused, "conflict"): the mod asks again next hour.

local util = require("@openrts/util")
local time = require("@openrts/time")
local Clock = require("../shared/clock")

local lastHour = -1
local told = 0 -- the hours told since the start; a hot reload keeps it (below)

local function wantedSpeed(): number
    if Clock.IsNight(time.TimeOfDay()) then
        return MOD.Settings.NightSpeed
    end
    return 1
end

time.Step:Connect(function(dt: number)
    local now = time.TimeOfDay()
    local hour = Clock.Hour(now)
    if hour == lastHour then
        return
    end
    local first = lastHour < 0
    lastHour = hour
    util.Debug("hour", hour)
    if MOD.Settings.Announce and not first then
        told += 1
        util.Debug("told", told)
        util.Log.Info(trf("clock.hour", Clock.Format(hour * 3600)))
    end
    local speed = wantedSpeed()
    if time.Speed ~= speed then
        local command = time.SetSpeed(speed)
        command.Finished:Once(function(ok: boolean, reason: string?)
            if not ok then
                util.Log.Warn(trf("clock.refused", speed, reason or ""))
            end
        end)
    end
end)

-- A setting changed by the admin: the pace now, not at the next hour.
MOD.SettingsChanged:Connect(function(name: string)
    if name == "NightSpeed" and Clock.IsNight(time.TimeOfDay()) then
        time.SetSpeed(MOD.Settings.NightSpeed)
    end
end)

-- A hot reload (the server's `mod reload day_clock`, the window's button, or
-- its files changed with the watch on): the old version's hour and count
-- handed to the new one between two ticks, so the hour is not told again
-- and the count goes on. Plain values only: the old version's functions
-- stop working once it is replaced.
MOD.Save = function(): any
    return { LastHour = lastHour, Told = told }
end

MOD.Load = function(data: any)
    if data then
        lastHour = data.LastHour
        told = data.Told
        util.Debug("told", told)
    end
end
