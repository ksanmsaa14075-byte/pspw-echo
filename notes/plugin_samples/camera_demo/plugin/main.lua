-- camera_demo: a test of reskate.camera on OrbiSkate. Copy this folder to /data/OrbiSkate/mods/camera_demo and enable it.
--
-- * R3 (camera height) on the board cycles high, low, first person (if first_person_cycle is on), then this plugin's
--   orbit camera around the skater, then high again (reskate.camera.cycle and the camera_cycle event).
-- * 10 s after loading, the plugin turns the Freecam on for 5 s (reskate.camera.free) with its height on R1 / L1
--   (reskate.camera.pad_flight), then off.
-- Every result is written to the log (klog), prefixed with the plugin's name.

local camera = reskate.camera
local orbiting, angle, since_log = false, 0, 0

local function say(what, ok, why)
    reskate.log(what .. ": " .. tostring(ok) .. (why and (" (" .. why .. ")") or ""))
end

local view = camera.get()
if view then
    reskate.log(string.format("camera at %.1f %.1f %.1f, fov %.1f, free %s", view.position.x, view.position.y,
        view.position.z, view.fov, tostring(view.free)))
else
    reskate.log("camera.get: no view yet")
end

reskate.on("camera_cycle", function(step)
    reskate.log("camera_cycle " .. step)
    orbiting = step == "enter"
    if not orbiting then camera.release() end
end)

reskate.on("tick", function(dt)
    camera.cycle(orbiting and "active" or "ready")
    if not orbiting then return end
    local at = reskate.skater.position()
    if not at then return end
    angle += dt / 1000 * 0.6 -- radians per second
    local eye = at + vector.create(math.cos(angle) * 4, 1.8, math.sin(angle) * 4)
    local ok, why = camera.look(eye, at + vector.create(0, 1, 0), 70)
    since_log += dt
    if since_log >= 1000 then
        since_log = 0
        say("look", ok, why)
        say("held", camera.held())
    end
end)

reskate.time.after(10000, function()
    say("pad_flight on", camera.pad_flight(true))
    say("free on", camera.free(true))
    reskate.time.after(5000, function()
        say("free off", camera.free(false))
        say("pad_flight off", camera.pad_flight(false))
    end)
end)
