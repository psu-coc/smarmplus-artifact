#!/usr/bin/env python3
"""Open /dev/ttyACM0 (115200 8N1 raw) before an OpenOCD reset; capture until done."""
import os, select, subprocess, sys, time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from _paths import openocd_bin, openocd_scripts  # noqa: E402

OPENOCD = openocd_bin()
SCRIPTS = openocd_scripts()

out_path = sys.argv[1]
hard_timeout = float(sys.argv[2]) if len(sys.argv) > 2 else 120.0

subprocess.run(['stty', '-F', '/dev/ttyACM0', '115200', 'cs8', '-cstopb', '-parenb', 'raw',
                '-echo', '-ixon', '-ixoff', 'clocal', 'cread'], check=True)
fd = os.open('/dev/ttyACM0', os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
buf = bytearray()
# drain stale bytes
t_end = time.monotonic() + 0.3
while time.monotonic() < t_end:
    r, _, _ = select.select([fd], [], [], 0.05)
    if r:
        try:
            os.read(fd, 8192)
        except BlockingIOError:
            pass

rr = subprocess.run([OPENOCD, '-s', SCRIPTS, '-f', 'board/st_nucleo_l5.cfg',
                     '-c', 'init', '-c', 'reset run', '-c', 'shutdown'],
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
print(f'reset_rc={rr.returncode}', flush=True)

deadline = time.monotonic() + hard_timeout
done_at = None
while time.monotonic() < deadline:
    r, _, _ = select.select([fd], [], [], 0.05)
    if r:
        try:
            data = os.read(fd, 8192)
        except BlockingIOError:
            data = b''
        buf.extend(data)
    if done_at is None and b'Done. Press RESET' in buf:
        done_at = time.monotonic()
    if done_at is not None and time.monotonic() - done_at > 1.0:
        break
os.close(fd)
with open(out_path, 'wb') as f:
    f.write(buf)
print(f'bytes={len(buf)} completed={done_at is not None}', flush=True)
