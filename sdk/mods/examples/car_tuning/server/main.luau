--!strict
-- The server's side. No polling: the trains module tells when a train
-- appears (trains.Added), and the mod sets what it wants then. For a train
-- a player or a dispatcher puts, the event comes before the train's first
-- step, so the values are there from the start.
--
-- car:GetData reads a value as the car has it now: its file's, or its own
-- once one was set. car:SetData is a command (the mod's `trains`): done in
-- the first phase of this tick; it sets the value for this car alone. The
-- names are the car file's, in PascalCase, a dot between the levels:
-- components.Describe("CarData") lists them, with the fields marked Spawn
-- that are set only as a car is made (its shape, its length, its axles).

local trains = require("@openrts/trains")

local s = MOD.Settings

local function tune(car: Car)
    if car.Kind == "freight" then
        -- Worn shoes: a share of the file's brake force.
        local force = car:GetData("Brakes.MaxBrakeForce")
        if type(force) == "number" and force > 0 then
            car:SetData("Brakes.MaxBrakeForce", force * s.BrakeForce / 100)
        end
    elseif car.Kind == "engine" then
        -- Both couplers of the locomotive hold a stronger pull.
        for coupler = 1, 2 do
            local path = `Couplings.{coupler}.BreakTension`
            local tension = car:GetData(path)
            if type(tension) == "number" and tension > 0 then
                car:SetData(path, tension * s.CouplerStrength / 100)
            end
        end
    end
end

trains.Added:Connect(function(train: Train)
    for _, car in train:Cars() do
        tune(car)
    end
end)
