#!/usr/bin/env python3
"""FNIRSI FNB58 (HID 2E3C:5558) reader over Linux hidraw, about 100 samples/s.

Protocol as in baryluk/fnirsi-usb-power-data-logger: after the init
reports the meter streams 64-byte reports; byte 1 == 0x04 carries four
15-byte samples (V, I as little-endian uint32 / 1e5). A keep-alive report
is sent every second. The report descriptor has no report IDs, so hidraw
writes are prefixed with a 0x00 report number.

Sample times use the host monotonic clock: sample k is placed at
a + b*k, where b is the least-squares sample period and a is the
lower envelope of (arrival - b*k) to strip USB delivery latency.

CLI: fnb58.py check [seconds]  -> prints V, I, P statistics.
"""
import glob, os, select, sys, threading, time

VID, PID = '00002E3C', '00005558'


def find_hidraw():
    for h in sorted(glob.glob('/sys/class/hidraw/hidraw*')):
        try:
            uevent = open(f'{h}/device/uevent').read().upper()
        except OSError:
            continue
        if f'HID_ID=0003:{VID}:{PID}' in uevent:
            return '/dev/' + os.path.basename(h)
    return None


def _report(cmd, crc):
    return b'\x00' + bytes([0xAA, cmd]) + b'\x00' * 61 + bytes([crc])


INIT = (_report(0x81, 0x8E), _report(0x82, 0x96), _report(0x82, 0x96))
KEEPALIVE = _report(0x83, 0x9E)


class FNB58:
    def __init__(self, path=None):
        self.path = path or find_hidraw()
        if not self.path:
            raise RuntimeError('FNB58 2E3C:5558 hidraw node not found')
        self.fd = os.open(self.path, os.O_RDWR | os.O_NONBLOCK)
        self.samples = []      # (k, V, I)
        self.packets = []      # (k_last, arrival_monotonic)
        self.bad = 0
        self._stop = threading.Event()
        self._thr = None

    def start(self):
        for r in INIT:
            os.write(self.fd, r)
        self._thr = threading.Thread(target=self._run, daemon=True)
        self._thr.start()

    def _run(self):
        last_ka = time.monotonic()
        k = 0
        while not self._stop.is_set():
            if select.select([self.fd], [], [], 0.05)[0]:
                try:
                    data = os.read(self.fd, 64)
                except BlockingIOError:
                    data = b''
                t = time.monotonic()
                if len(data) == 64 and data[0] == 0xAA and data[1] == 0x04:
                    for j in range(4):
                        o = 2 + 15 * j
                        v = int.from_bytes(data[o:o + 4], 'little') / 1e5
                        i = int.from_bytes(data[o + 4:o + 8], 'little') / 1e5
                        self.samples.append((k, v, i))
                        k += 1
                    self.packets.append((k - 1, t))
                elif data:
                    self.bad += 1
            if time.monotonic() - last_ka >= 1.0:
                os.write(self.fd, KEEPALIVE)
                last_ka = time.monotonic()

    def stop(self):
        self._stop.set()
        if self._thr:
            self._thr.join(2.0)
        os.close(self.fd)

    def timeline(self):
        """Return [(t, V, I)] on the host monotonic clock."""
        pk = self.packets
        if len(pk) < 2:
            return [(t, v, i) for (_, t), (_, v, i) in zip(pk, self.samples)]
        n = len(pk)
        mk = sum(p[0] for p in pk) / n
        mt = sum(p[1] for p in pk) / n
        b = (sum((p[0] - mk) * (p[1] - mt) for p in pk) /
             sum((p[0] - mk) ** 2 for p in pk))
        a = min(t - b * kk for kk, t in pk)
        self.period = b
        return [(a + b * kk, v, i) for kk, v, i in self.samples]


def check(seconds=5.0):
    m = FNB58()
    print(f'device={m.path}')
    m.start()
    time.sleep(seconds)
    m.stop()
    tl = m.timeline()
    if not tl:
        print('no samples')
        return 1
    V = [s[1] for s in tl]
    I = [s[2] for s in tl]
    P = [v * i for v, i in zip(V, I)]
    rate = (len(tl) - 1) / (tl[-1][0] - tl[0][0]) if len(tl) > 1 else 0
    print(f'samples={len(tl)} rate={rate:.1f}/s bad_reports={m.bad}')
    print(f'V min/mean/max = {min(V):.4f}/{sum(V)/len(V):.4f}/{max(V):.4f} V')
    print(f'I min/mean/max = {min(I):.5f}/{sum(I)/len(I):.5f}/{max(I):.5f} A')
    print(f'P mean = {1000*sum(P)/len(P):.1f} mW')
    ok = 4.5 <= sum(V) / len(V) <= 5.5 and min(I) > 0.03
    print('CHECK', 'PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    if len(sys.argv) >= 2 and sys.argv[1] == 'check':
        raise SystemExit(check(float(sys.argv[2]) if len(sys.argv) > 2 else 5.0))
    print(__doc__)
