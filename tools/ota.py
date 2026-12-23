"""Build, inspect and send firmware updates.

    ota.py sign app.bin --version 1.2.0 --security 1 --hw 0x411 -o app-1.2.0.img
    ota.py pack app-1.2.0.img [--base app-1.1.0.img] -o update.pkg
    ota.py info --port /dev/ttyUSB0
    ota.py send update.pkg --port /dev/ttyUSB0
    ota.py flash-image --boot boot.bin --app app-1.0.0.img -o flash.bin

--port also takes socket://host:port, which is how the emulator is reached.
"""
import argparse
import struct
import sys
import time
from pathlib import Path

import otalib

RESULTS = ["ok", "device is still testing its current image", "wrong size", "bad format",
           "signature, key or hardware check failed", "not newer than the running version",
           "delta was made for a different base image", "malformed patch", "flash error",
           "result does not match the signed hash", "out of sequence"]
PHASES = ["idle", "update ready, reset to install", "swapping", "testing", "reverting"]
LAST = ["none", "confirmed", "reverted", "rejected"]


class OtaError(Exception):
    pass


def crc16(data):
    c = 0xFFFF
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = (c << 1 ^ 0x1021 if c & 0x8000 else c << 1) & 0xFFFF
    return c


class Link:
    def __init__(self, port, baud=115200):
        import serial
        self.port = serial.serial_for_url(port, baud, timeout=0.05)
        self.buf = self.log = b""  # log: everything received, for diagnosis

    def request(self, kind, expect, payload=b"", timeout=3.0, tries=5):
        body = kind + struct.pack("<H", len(payload)) + payload
        frame = b"\xA5" + body + struct.pack("<H", crc16(body))
        for _ in range(tries):
            self.buf = b""
            self.port.write(frame)
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                data = self.port.read(256)
                self.buf += data
                self.log += data
                got = self._parse()
                while got and got[0] != expect:  # late answer to an earlier retry
                    got = self._parse()
                if got:
                    return got[1]
        raise OtaError("no answer from the device")

    def _parse(self):
        # Log text shares the line, so look for a frame with a valid CRC anywhere.
        i = self.buf.find(b"\xA5")
        while i >= 0:
            if len(self.buf) >= i + 4:
                n = struct.unpack_from("<H", self.buf, i + 2)[0]
                f = self.buf[i + 1:i + 6 + n]
                if len(f) == n + 5 and crc16(f[:-2]) == struct.unpack("<H", f[-2:])[0]:
                    self.buf = self.buf[i + 6 + n:]
                    return f[:1], f[3:-2]
            i = self.buf.find(b"\xA5", i + 1)
        return None

    def info(self, **kw):
        v = struct.unpack("<IIIIBBBxI32s", self.request(b"I", b"i", **kw))
        return dict(zip(("version", "security", "floor", "size", "phase", "attempts", "last",
                         "last_version", "hash"), v))

    def ack(self, kind, payload=b"", **kw):
        result, offset = struct.unpack("<BI", self.request(kind, b"k", payload, **kw))
        if result:
            raise OtaError(RESULTS[result] if result < len(RESULTS) else f"error {result}")
        return offset

    def send(self, package, progress=lambda done, total: None):
        self.ack(b"B", struct.pack("<I", len(package)))
        off = stalls = 0
        while off < len(package):
            # Long timeout: erasing flash can take seconds.
            new = self.ack(b"D", struct.pack("<I", off) + package[off:off + 256], timeout=8)
            stalls = stalls + 1 if new <= off else 0
            if stalls > 5 or new > len(package):
                raise OtaError("the transfer does not advance")
            off = new
            progress(off, len(package))
        self.ack(b"E", timeout=8)

    def reset(self):
        self.ack(b"R", tries=1)


def describe(d):
    s = (f"running {otalib.show_version(d['version'])} ({d['size']} bytes), security {d['security']}, "
         f"floor {d['floor']}, {PHASES[d['phase']]}")
    if d["last"]:
        s += f"; last update: {otalib.show_version(d['last_version'])} {LAST[d['last']]}"
    return s


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("sign")
    p.add_argument("bin")
    p.add_argument("--version", required=True)
    p.add_argument("--security", type=int, default=1)
    p.add_argument("--hw", type=lambda s: int(s, 0), required=True)
    p.add_argument("--key", default="keys/private_key.pem")
    p.add_argument("-o", required=True)
    p = sub.add_parser("pack")
    p.add_argument("image")
    p.add_argument("--base", help="make a delta against this image")
    p.add_argument("-o", required=True)
    p = sub.add_parser("flash-image")
    p.add_argument("--boot")
    p.add_argument("--app", required=True)
    p.add_argument("-o", required=True)
    for name in ("info", "send"):
        p = sub.add_parser(name)
        p.add_argument("--port", required=True)
        if name == "send":
            p.add_argument("package")
            p.add_argument("--no-reset", action="store_true")
    a = ap.parse_args()

    if a.cmd == "sign":
        from cryptography.hazmat.primitives.serialization import load_pem_private_key
        key = load_pem_private_key(Path(a.key).read_bytes(), None)
        image = otalib.make_image(Path(a.bin).read_bytes(), otalib.parse_version(a.version), a.security, a.hw, key)
        Path(a.o).write_bytes(image)
        print(f"{a.o}: version {a.version}, {len(image)} bytes")
    elif a.cmd == "pack":
        new = Path(a.image).read_bytes()
        pkg = otalib.make_package(new, Path(a.base).read_bytes() if a.base else None)
        Path(a.o).write_bytes(pkg)
        print(f"{a.o}: {'delta' if a.base else 'full'}, {len(pkg)} bytes ({len(pkg) / len(new):.0%} of the image)")
    elif a.cmd == "flash-image":
        flash = bytearray(b"\xFF" * 0x80000)
        boot = Path(a.boot).read_bytes() if a.boot else b""
        app = Path(a.app).read_bytes()
        if len(boot) > 0x8000 or len(app) > 0x20000:
            sys.exit("does not fit")
        flash[:len(boot)] = boot
        flash[0x20000:0x20000 + len(app)] = app
        Path(a.o).write_bytes(flash)
    else:
        link = Link(a.port)
        print(describe(link.info()))
        if a.cmd == "send":
            link.send(Path(a.package).read_bytes(),
                      lambda d, t: print(f"\r{d}/{t} bytes", end="", flush=True))
            print("\ninstalled in slot B")
            if not a.no_reset:
                link.reset()
                time.sleep(1)
                print(describe(link.info(tries=20)))


if __name__ == "__main__":
    try:
        main()
    except (OtaError, OSError, ValueError) as e:
        sys.exit(f"error: {e}")
