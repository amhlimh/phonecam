#!/usr/bin/env python3
"""Pretends to be the phone: sends a test video to the receiver using the PhoneCam protocol.

  python3 tools/test_sender.py 127.0.0.1 8555 [--bad-wifi] [--size 1280x720] [--seconds 12]

--bad-wifi holds data back and releases it in bursts, like a congested Wi-Fi link.
Needs ffmpeg in PATH. Used to test the receiver without an iPhone.
"""
import argparse, random, socket, struct, subprocess, time

ap = argparse.ArgumentParser()
ap.add_argument("host"); ap.add_argument("port", type=int)
ap.add_argument("--size", default="1280x720")
ap.add_argument("--seconds", type=int, default=12)
ap.add_argument("--fps", type=int, default=30)
ap.add_argument("--bad-wifi", action="store_true")
ap.add_argument("--raw", action="store_true", help="old protocol v0: no length prefix")
a = ap.parse_args()

raw = subprocess.run(
    ["ffmpeg", "-loglevel", "error", "-f", "lavfi", "-i", f"testsrc=size={a.size}:rate={a.fps}",
     "-t", str(a.seconds), "-pix_fmt", "yuv420p", "-c:v", "libx264", "-profile:v", "baseline",
     "-tune", "zerolatency", "-g", str(a.fps), "-bsf:v", "h264_metadata=aud=insert", "-f", "h264", "-"],
    check=True, capture_output=True).stdout

# Split into access units at each Access Unit Delimiter (NAL type 9).
AUD = b"\x00\x00\x00\x01\x09"
starts = []
i = raw.find(AUD)
while i != -1:
    starts.append(i)
    i = raw.find(AUD, i + 1)
frames = [raw[s:e] for s, e in zip(starts, starts[1:] + [len(raw)])]

random.seed(1)
sock = socket.create_connection((a.host, a.port))
sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
t0 = time.monotonic()
pending = bytearray()
next_release = t0
for n, f in enumerate(frames):
    due = t0 + n / a.fps
    while time.monotonic() < due:
        time.sleep(0.001)
    pending += (f if a.raw else struct.pack(">I", len(f)) + f)
    if a.bad_wifi:
        # The link only lets data through now and then, in bursts.
        if time.monotonic() >= next_release:
            sock.sendall(pending); pending.clear()
            next_release = time.monotonic() + random.choice([0.02, 0.02, 0.05, 0.12, 0.25])
    else:
        sock.sendall(pending); pending.clear()
if pending:
    sock.sendall(pending)
sock.close()
print(f"sent {len(frames)} frames")
