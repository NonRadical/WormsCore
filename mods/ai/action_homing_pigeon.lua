-- Action "homing_pigeon": go to a spot a pigeon reaches an enemy from, mark the enemy, let it go, and walk to the best scoring spot the retreat time allows.
-- It leaves at a power of its own, steers at the marker after half a second for four and a half, and turns away from land in its way.

return require("shooter").action({
    name = "homing_pigeon",
    weapon = "homing_pigeon",
    homing = true,
    hurts_within = 50,
    keep_clear = 152, -- The blast costs health out to 2 * (damage + 2) px: damage 75.
})
