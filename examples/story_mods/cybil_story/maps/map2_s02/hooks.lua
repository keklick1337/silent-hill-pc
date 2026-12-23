-- Cybil's story: Central Silent Hill plays what Old Silent Hill plays for her. Both maps have the game's track 6, so
-- it plays on across the service gate and back without being loaded again. The mix is the one of Old Silent Hill's
-- streets (map_music.map2_s00 of the game): its day layer while Central is light and its night layer once the town
-- is dark (central_night, from the siren in Green Lion Antiques on), each fading at the streets' own pace. The game's
-- mix of Central adds layers by the rooms and the flags of Harry's story (the hospital's street, the antique shop's
-- key); those are his and are left out. A track just loaded (coming out of the station or the shop) starts from
-- silence, as every track of the game does. Harry's game keeps the game's mix.
local STREET_LIMITS = { 128, 128, 128, 0, 128, 0, 0, 0 }  -- the layer volumes of the game's streets (0..255)
local DAY, NIGHT = 2, 4                                   -- layer 1, layer 2
local FADE = 409                                          -- Q12 per second: 0.1, the streets' fade

extend("bgm", function(base, init)
    if not sh.flag.get("cybil_story:as_cybil") then
        return base(init)
    end
    local dark = (sh.world.effects_flags() & 2) ~= 0 or sh.flag.get("cybil_story:central_night")
    map_music.mix(dark and NIGHT or DAY, FADE, STREET_LIMITS)
end)
