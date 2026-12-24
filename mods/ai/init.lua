-- Scripts for computer-controlled worms. Needs wkAI.dll (declared in mod.toml), which adds the tables `nav` and `ai`.
-- Each script is a module with on_turn(worm) and on_frame(worm), called for the worm whose turn it is.
-- "wkai=<name>" on the command line picks the script: movetest, brain (brain-free lets worms fly without a jet pack in stock), otherwise the self test of the nav calls.

local names = { movetest = "movetest", shottest = "shottest", brain = "brain", ["brain-free"] = "brain", ["brain-bomb"] = "brain" }
local script = require(names[ai.arg("wkai") or ""] or "selftest")
local current

wa.on.worm_message(function(worm, msg)
  if not worm.turn then return end
  if worm.id ~= current then
    current = worm.id
    script.on_turn(worm)
  end
  -- Calls the on_done of a move that has ended.
  ai.tick()
  script.on_frame(worm)
end, { msgs = { wa.msg.FRAME_FINISH } })

wa.log("local.ai loaded")
