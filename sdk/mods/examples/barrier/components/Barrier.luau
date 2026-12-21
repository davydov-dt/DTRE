--!strict
-- The road barrier's component, "barrier/Barrier" (this file's name).
-- On the server its Tick closes the barrier while a train is within Reach:
-- Open written from the mods' slot is a command, applied in the tick's
-- first phase and then sent to the players near it. In each player's game
-- the same Tick swings the drawn arm towards Open, a little every frame,
-- through the object's Visual (the player's own: never sent): the whole
-- model, or only its node named Arm (Visual:Node) when the model is the
-- barrier with its post.

local trains = require("@openrts/trains")

COMPONENT.Label = "Шлагбаум"
COMPONENT.Relevance = "Near" -- players within Radius get it
COMPONENT.Radius = 1500
COMPONENT.NetRate = 2 -- its changes at most twice a second
COMPONENT.Fields = {
    Open = { Default = true, Label = "Открыт", Replicated = true },
    Reach = { Default = 300, Label = "Опускается, когда поезд ближе", Unit = "м", Min = 50, Max = 2000 },
    Seconds = { Default = 6, Label = "Опускается за", Unit = "с", Min = 1, Max = 30, Replicated = "Initial" },
    Arm = { Default = "", Label = "Узел стрелы в модели (пусто: вся модель — стрела)", Replicated = "Initial" },
}

local UP = 85 -- degrees, the arm raised

-- Is a car of any train within the barrier's Reach?
local function trainNear(self): boolean
    local here = self.Object.Transform.Position
    for _, train in trains.All() do
        for _, car in train:Cars() do
            local place = car.Place
            if place and place.Position and place.Position:Distance(here) < self.Reach then
                return true
            end
        end
    end
    return false
end

function COMPONENT:Start()
    -- The arm drawn as the barrier is now (a player coming later sees it so).
    self:GetTable().angle = if self.Open then UP else 0
end

function COMPONENT:Tick(dt: number)
    if SERVER then
        local open = not trainNear(self)
        if open ~= self.Open then
            self.Open = open
        end
        return
    end
    local own = self:GetTable()
    local goal = if self.Open then UP else 0
    local step = UP / self.Seconds * dt
    if own.angle < goal then
        own.angle = math.min(goal, own.angle + step)
    else
        own.angle = math.max(goal, own.angle - step)
    end
    if self.Arm == "" then
        self.Object.Visual.Rotation = vector.create(0, 0, own.angle)
    else
        -- One handle a name: asked once, kept.
        own.arm = own.arm or self.Object.Visual:Node(self.Arm)
        own.arm.Rotation = vector.create(0, 0, own.angle)
    end
end

function COMPONENT:FieldChanged(name: string, old: any)
    if SERVER and name == "Open" then
        print(if self.Open then "шлагбаум поднят" else "шлагбаум опущен: поезд рядом")
    end
end

-- A reload keeps the drawn angle (the new code's Load gets what Save gave).
function COMPONENT:Save()
    return { angle = self:GetTable().angle }
end

function COMPONENT:Load(data)
    self:GetTable().angle = data.angle
end
