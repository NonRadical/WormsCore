-- Action "blast": the bazooka as a digging tool, for a worm that can neither shoot an enemy nor get nearer to one.
-- It goes to a spot a safe distance from where the shell will go off, fires at the land in the way of the nearest enemy and retreats; turn after turn that opens the way.

return require("shooter").action({
    name = "blast",
    weapon = "bazooka",
    spots_per_frame = 4, -- A shell is quick to work out.
    hurts_within = 45,
    keep_clear = 70,  -- Pixels the worm and its team keep from where the shell goes off.
    blast = true,     -- A shell that only breaks land counts.
    ground_only = true, -- No flight is spent on a hole.
    min_gain = 40,    -- Pixels nearer to the enemy than the worm stands the hole must be.
    hole_value = 0.5, -- What a hole right by the enemy is worth as hit quality; less the further off.
})
