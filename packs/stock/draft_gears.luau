-- openRTS's stock rules: the draft gear behind the СА-3 coupler (the pack
-- openrts-stock, docs/scripting.md "Stock rules"; docs/train.md
-- "Couplers"). It counts only under openRTS's couplers (the Train
-- window's setting); RTS's spring from the files stays otherwise.
--
-- Testers (2026-12-10): one СА-3 with the Ш-1-ТМ for every freight car
-- and every locomotive (a passenger locomotive's gear is the same; the
-- ЭП2К's and ЭП20's differences are not counted). multiple_units.luau
-- takes it off the multiple units' cars (Type ( Engine ) as a
-- locomotive's).
--
-- Passenger cars (2026-12-12, experimental): "passenger", the gear the
-- Train window's setting gives them: the rubber Р-2П or Р-5П, or the
-- files' couplings (then such a train stays on RTS's springs).

function car(c)
    if c.type == "freight" or c.type == "engine" or c.type == "tender" then
        c.draft_gear = "Ш-1-ТМ"
    elseif c.type == "passenger" then
        c.draft_gear = "passenger"
    end
end
