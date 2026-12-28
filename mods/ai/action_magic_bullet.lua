-- Action "magic_bullet": go to a spot a magic bullet reaches an enemy from, mark the enemy, fire, and walk to the best scoring spot the retreat time allows.
-- It leaves at a power of its own, steers at the marker almost at once for ten seconds, and turns away from land in its way.

return require("shooter").action({
    name = "magic_bullet",
    weapon = "magic_bullet",
    homing = true,
    hurts_within = 45,
    keep_clear = 202, -- The blast costs health out to 2 * (damage + 2) px: damage 100.
})
