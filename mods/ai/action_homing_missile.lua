-- Action "homing_missile": go to a spot a homing missile reaches an enemy from, mark the enemy, fire, and walk to the best scoring spot the retreat time allows.
-- It flies as thrown for half a second, then steers straight at the marker for three and a half; land between is not avoided.

return require("shooter").action({
    name = "homing_missile",
    weapon = "homing_missile",
    homing = true,
    spots_per_frame = 1, -- Aim and power are both searched.
    hurts_within = 45,
    keep_clear = 102, -- The blast costs health out to 2 * (damage + 2) px: damage 50.
})
