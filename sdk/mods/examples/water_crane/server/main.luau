--!strict
-- The server's side: the crane put where the settings say; every player near
-- it gets it, its model from this mod's own files.

local world = require("@openrts/world")

local s = MOD.Settings
world.Create("Гидроколонка", {
    Position = Vector.new(s.X, s.Y, s.Z),
    Rotation = vector.create(0, s.Heading, 0),
    Tags = { "water_crane" },
    Components = {
        Crane = { Reach = s.Reach },
        Model = { File = "@water_crane/models/crane.glb" },
    },
})
