-- Smoke test pack: proves the DLL loads packs from Mods/ and callbacks fire.
wa.log("local.starter loaded")

wa.on.turn_start(function(event)
  wa.log("turn start for worm " .. tostring(event.worm.id))
end)

wa.on.hurt(function(hit)
  if hit.phase == "post" and hit.lost > 0 then
    wa.log(hit.kind .. " -" .. tostring(hit.lost) .. " hp")
  end
end)
