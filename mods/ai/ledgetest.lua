-- "wkai=ledgetest wkto=x,y": players' worms, and each turn the worm with the turn is put at x,y while the one from the turn before goes back where it was.
-- For looking at one place on a map by hand: what the overlay shows there and what a worm can really do.

local M = { players = true }

M.lift = 20 -- Pixels above the spot the worm is let go from.

local target, last, turn = nil, nil, 0

local function parse()
    local text = ai.arg("wkto") or ""
    local comma = string.find(text, ",", 1, true)
    if not comma then return nil end
    local x, y = tonumber(string.sub(text, 1, comma - 1)), tonumber(string.sub(text, comma + 1))
    return x and y and { x = x, y = y } or nil
end

function M.on_turn(worm)
    turn = turn + 1
    target = target or parse()
    if not target then
        wa.log("LEDGE: no wkto=x,y given")
        return
    end
    if last and last.id ~= worm.id then
        for _, other in ipairs(wa.worms.all()) do
            if other.id == last.id then other:warp({ x = last.x, y = last.y - M.lift, vx = 0, vy = 0 }) end
        end
    end
    last = { id = worm.id, x = worm.x, y = worm.y }
    local ok = worm:warp({ x = target.x, y = target.y - M.lift, vx = 0, vy = 0 })
    wa.log(string.format("LEDGE turn %d: worm %d from %.0f,%.0f to %d,%d: %s", turn, worm.id, last.x, last.y, target.x, target.y, tostring(ok)))
end

function M.on_frame(worm)
end

return M
