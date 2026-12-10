-- OrbiSkate HUD demo: steps through reskate.hud every 6 s, each step said in a toast and the log.
-- 1 corner hidden (d-pad and score HUD), 2 corner back, 3 a plugin's score line (set every tick), 4 whole HUD hidden,
-- 5 all back.
local steps = { "corner hidden", "corner back", "score line", "HUD hidden", "all back" }
local step, left, points, last_why = 0, 0, 0, nil

local function go(n)
    step = n
    reskate.ui.toast("hud_demo: " .. steps[n])
    print("hud_demo: " .. steps[n])
    if n == 1 then
        print("corner", reskate.hud.corner(true))
    elseif n == 2 then
        print("corner", reskate.hud.corner(false))
    elseif n == 4 then
        print("score_line clear", reskate.hud.score_line(nil))
        reskate.hud.hide(true)
    elseif n == 5 then
        reskate.hud.hide(false)
    end
end

reskate.on("tick", function(dt)
    left -= dt
    if left <= 0 then
        left = 6000
        go(step % #steps + 1)
    end
    if step == 3 then
        points += 7
        local ok, why = reskate.hud.score_line({
            tricks = { "Kickflip", "Heelflip", "Varial Kickflip" },
            points = points,
            line = 12000,
            multiplier = 3,
            timer = math.max(0, left / 6000),
        })
        if not ok and why ~= last_why then print("score_line refused: " .. tostring(why)) end
        last_why = why
    end
end)
