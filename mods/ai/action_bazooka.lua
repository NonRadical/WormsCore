-- Action "bazooka": go to a spot a shell reaches an enemy from, shoot, and walk to the best scoring spot the retreat time allows.

return require("shooter").action({
    name = "bazooka",
    weapon = "bazooka",
    spots_per_frame = 4, -- A shell is quick to work out.
    hurts_within = 45, -- Pixels from where the shell goes off to a worm that still count as a hit.
    keep_clear = 70,   -- Pixels the worm and its team keep from where the shell goes off.
})
