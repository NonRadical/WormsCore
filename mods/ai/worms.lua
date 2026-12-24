-- Lists of worms by side.

local M = {}

local function by_team(worm, same)
  local list = {}
  for _, other in ipairs(wa.worms.all()) do
    if other.id ~= worm.id and (other.team == worm.team) == same then list[#list + 1] = other end
  end
  return list
end

-- The worms of every other team.
function M.enemies(worm) return by_team(worm, false) end

-- The other worms of its team.
function M.allies(worm) return by_team(worm, true) end

return M
