--!strict
-- The server's side: the barrier put where the settings say. world.Create
-- is a command applied in the first phase of the next tick; its Result is
-- the object. Every player near it gets it, its model drawn by the game.

local world = require("@openrts/world")

local s = MOD.Settings
local made = world.Create("Шлагбаум", {
    Position = Vector.new(s.X, s.Y, s.Z),
    Rotation = vector.create(0, s.Heading, 0),
    Tags = { "barrier" },
    Components = {
        Barrier = { Reach = s.Reach, Arm = s.Arm },
        Model = { File = s.Model },
    },
})

made.Finished:Connect(function(ok: boolean, why: string?)
    if ok then
        print("шлагбаум поставлен:", made.Result.Id)
    else
        print("шлагбаум не поставлен:", why)
    end
end)
