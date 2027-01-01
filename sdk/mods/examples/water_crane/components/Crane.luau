--!strict
-- The water crane's component, "water_crane/Crane" (this file's name). On the
-- server its Tick turns the crane out while a train stands within Reach. In
-- each player's game the object's Animator plays the model's own graph
-- (models/crane.animgraph.json5, found by its name beside the model): here
-- only its parameters are set and its events heard.

local anim = require("@openrts/anim")
local trains = require("@openrts/trains")
local util = require("@openrts/util")

COMPONENT.Label = "Гидроколонка"
COMPONENT.Relevance = "Near" -- players within Radius get it
COMPONENT.Radius = 1000
COMPONENT.NetRate = 2
COMPONENT.Fields = {
    Out = { Default = false, Label = "Повёрнута к пути", Replicated = true },
    Reach = { Default = 30, Label = "Поворачивается к поезду ближе", Unit = "м", Min = 5, Max = 500 },
}

-- Does a train stand within the crane's Reach?
local function trainStands(self): boolean
    local here = self.Object.Transform.Position
    for _, train in trains.All() do
        if math.abs(train.Speed) < 0.1 then
            for _, car in train:Cars() do
                local place = car.Place
                if place and place.Position and place.Position:Distance(here) < self.Reach then
                    return true
                end
            end
        end
    end
    return false
end

function COMPONENT:Start()
    if SERVER then
        return
    end
    -- The graph beside the model; one of the mod's own by its path:
    -- anim.Of(self, { Graph = "crane.animgraph.json5" }) (in client/ or shared/).
    local figure = anim.Of(self)
    figure:Set("out", self.Out)
    -- "clank" is in the clip "jolt" itself, "goes_out" is the graph's.
    local clanks = 0
    figure:On("clank", function()
        clanks += 1
        util.Debug("clanks", clanks)
    end)
    figure:On("goes_out", function()
        figure:Fire("jolt")
    end)
    self:GetTable().figure = figure
end

function COMPONENT:Tick(dt: number)
    if SERVER then
        local out = trainStands(self)
        if out ~= self.Out then
            self.Out = out
        end
    end
end

function COMPONENT:FieldChanged(name: string, old: any)
    local figure = self:GetTable().figure
    if figure and name == "Out" then
        figure:Set("out", self.Out)
    end
end
