# Writes sounds/beep.wav: 0.25 s of 880 Hz falling away, 22050 Hz mono 16-bit (the plugin resamples it to 48 kHz).
import math
import os
import struct
import wave

rate, seconds = 22050, 0.25
frames = b"".join(
    struct.pack("<h", int(20000 * math.exp(-12 * i / rate) * math.sin(2 * math.pi * 880 * i / rate)))
    for i in range(int(rate * seconds))
)
path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "sounds", "beep.wav")
with wave.open(path, "wb") as w:
    w.setnchannels(1)
    w.setsampwidth(2)
    w.setframerate(rate)
    w.writeframes(frames)
