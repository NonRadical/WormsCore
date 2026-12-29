-- Scripts for computer-controlled worms. Needs wkAI.dll (declared in mod.toml), which adds the tables `nav` and `ai`.
-- It takes the place of the stock computer player: worms of computer teams are moved by a script here, players' worms are left alone.
-- Each script is a module with on_turn(worm) and on_frame(worm), called for the computer's worm whose turn it is.
-- "wkai=<name>" on the command line picks the script: brain (the default; brain-free lets worms fly without a jet pack in stock), movetest, shottest or selftest.

local names = { movetest = "movetest", cratetest = "cratetest", stacktest = "stacktest", ["stack-homing"] = "stacktest", ledgetest = "ledgetest", teletest = "teletest", homingtest = "homingtest", allytest = "allytest", allyshot = "allytest", overlaptest = "overlaptest", drilltest = "drilltest", chutetest = "chutetest", chutefall = "chutefall", walltest = "walltest", drumtest = "drumtest", droptest = "droptest", torchtest = "torchtest", uzitest = "uzitest", meleetest = "meleetest", closetest = "closetest", ["brain-melee"] = "brain", ["brain-ledge"] = "brain", perchtest = "perchtest", shottest = "shottest", selftest = "selftest", brain = "brain", ["brain-free"] = "brain", ["brain-bomb"] = "brain", ["brain-tunnel"] = "brain", ["brain-dig"] = "brain", ["brain-clear"] = "brain", ["brain-crates"] = "brain", ["brain-teleport"] = "brain", ["brain-homing"] = "brain", ["brain-bullet"] = "brain", ["brain-error"] = "brain", ["brain-mixed"] = "brain", ["brain-dim"] = "brain", ["brain-sharp"] = "brain", ["bomb-dim"] = "brain", ["dim-vs-sharp"] = "brain", ["sharp-vs-dim"] = "brain" }
local script = require(names[ai.arg("wkai") or ""] or "brain")
local current

require("stats")

ai.replace_cpu(true)

wa.on.worm_message(function(worm, msg)
  -- A script with `players` set also gets the turns of players' worms.
  if not worm.turn or not (script.players or ai.is_cpu(worm)) then return end
  if worm.id ~= current then
    current = worm.id
    -- "wkdrums=0" takes the oil drums off the map by putting them in the water, for tests that want bare land.
    if ai.arg("wkdrums") == "0" then
      for _, drum in ipairs(wa.oil.all()) do
        wa.log("drum at " .. drum.x .. "," .. drum.y .. " sunk: " .. tostring(drum:warp({ x = drum.x, y = wa.world.water() + 40, vx = 0, vy = 0 })))
      end
    end
    script.on_turn(worm)
  end
  -- Calls the on_done of a move that has ended.
  ai.tick()
  require("scoring").fresh()
  script.on_frame(worm)
end, { msgs = { wa.msg.FRAME_FINISH } })

wa.log("local.ai loaded")
