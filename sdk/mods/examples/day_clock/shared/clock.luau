--!strict
-- The day's hours: shared by the server's and the players' scripts.

local Clock = {}

-- "22:00" from seconds since midnight.
function Clock.Format(seconds: number): string
    local minutes = math.floor(seconds / 60) % (24 * 60)
    return string.format("%02d:%02d", minutes // 60, minutes % 60)
end

function Clock.Hour(seconds: number): number
    return math.floor(seconds / 3600) % 24
end

-- From 22:00 to 6:00.
function Clock.IsNight(seconds: number): boolean
    local hour = Clock.Hour(seconds)
    return hour >= 22 or hour < 6
end

return Clock
