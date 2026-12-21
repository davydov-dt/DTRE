--!strict
-- The server's side: it loads the mod's own DLL and calls it. The DLL does
-- not see Luau itself: it works with the values through the host's table
-- (sdk/native/openrts_luau.h), and reaches the game by the same doors as
-- this file does (require("@openrts/..."), a handle's fields and methods).

local time = require("@openrts/time")
local util = require("@openrts/util")

-- Raises with the reason when the module may not load: natives are off,
-- this file is not confirmed, the mod is not installed by hand.
local hello = require("@native/hello")

util.Log.Info(hello.Greet("openRTS"))
util.Log.Info(`2 + 3 + 4 = {hello.Sum({ 2, 3, 4 })}`)

-- An object of the module's own, with methods.
local counter = hello.Counter(10)
counter:Add(5)
util.Debug("counter", counter:Value())

-- A Luau function the module keeps and calls back.
hello.Keep(function(x: number)
    return x * 2
end)
util.Debug("doubled", hello.CallKept(21))

-- The module connects its own function to time.Step.
hello.CountSteps()
time.Step:Connect(function()
    util.Debug("steps", hello.Steps())
end)
