-- audio_demo: reskate.audio on OrbiSkate. In a level: a beep at the skater every 2 s, a motor at the listener whose
-- pitch follows the skater's speed for 10 s, and a beep left 15 m behind where the skater stood (quieter as it goes).
local beep = "sounds/beep.wav"
local motor, motor_until, next_beep, spot = nil, 0, 0, nil

reskate.audio.preload(beep, function(ok, why)
	reskate.log("preload " .. beep .. ": " .. tostring(ok) .. (why and (" " .. why) or ""))
end)

reskate.on("level_loaded", function(level)
	local id, why = reskate.audio.play("motor", { position = "listener", volume = 0.25, throttle = 0.4, loop = true })
	reskate.log("motor in " .. level .. ": " .. tostring(id) .. (why and (" " .. why) or ""))
	motor = id or nil
	motor_until = reskate.time.now() + 10000
	spot = reskate.skater.position()
end)

reskate.on("tick", function()
	local now = reskate.time.now()
	if motor then
		if now >= motor_until then
			reskate.audio.stop(motor)
			reskate.log("motor stopped, playing = " .. tostring(reskate.audio.playing(motor)))
			motor = nil
		else
			local speed = reskate.skater.speed() or 0
			reskate.audio.set(motor, { throttle = math.clamp(speed / 10, 0, 1), speed = speed })
		end
	end
	if now >= next_beep then
		next_beep = now + 2000
		local id, why = reskate.audio.play(beep, { position = "skater", volume = 0.8 })
		if not id then reskate.log("beep: " .. tostring(why), "warn") end
		if spot then reskate.audio.play(beep, { position = spot, range = 15, pitch = 0.5 }) end
	end
end)
