-- Action "grenade": go to a spot a grenade can be thrown at an enemy from, throw, and walk to the best scoring spot the retreat time allows.

return require("shooter").action({
    name = "grenade",
    weapon = "grenade",
    skill = "agi",   -- A throw goes by agility; other weapons go by intelligence.
    hurts_within = 50, -- Pixels from where the grenade goes off to a worm that still count as a hit.
    keep_clear = 102, -- The blast costs health out to 2 * (damage + 2) px: damage 50.
})
