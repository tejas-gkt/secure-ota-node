"""Whole update cycle on an emulated Cortex-M3: the real bootloader and
application binaries, updated over the serial protocol, with real watchdog
resets. Power cuts stop the emulator halfway through a chosen flash operation.

    make qemu && python3 tests/test_qemu.py build/qemu
"""
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import ota  # noqa: E402
import otalib  # noqa: E402

BUILD = Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / "build/qemu").resolve()
PENDING, SWAP = 1, 2  # core/journal.h
CUTS = (1, 2, 3, 30, 66, 67, 68, 69, 100, 131, 132, 133, 134, 160, 196, 197)  # flash operation number


class Board:
    def __init__(self, folder):
        self.dir, self.proc, self.link = Path(folder), None, None
        shutil.copy(BUILD / "flash.bin", self.dir / "flash.bin")

    def on(self, connect=True):
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        self.proc = subprocess.Popen(
            ["qemu-system-arm", "-M", "mps2-an385", "-display", "none", "-monitor", "none",
             "-kernel", BUILD / "boot.elf", "-semihosting-config", "enable=on,target=native",
             "-serial", f"tcp:127.0.0.1:{port},server=on,wait={'on' if connect else 'off'}"],
            cwd=self.dir, stdin=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if connect:
            for _ in range(100):
                try:
                    self.link = ota.Link(f"socket://127.0.0.1:{port}")
                    return
                except Exception:
                    time.sleep(0.05)
            raise RuntimeError("emulator did not start")

    def cut_power(self):
        self.proc.kill()
        self.proc.wait()

    def journal(self):
        """(phase, step) of the newest boot record, read from the flash file."""
        data, best = (self.dir / "flash.bin").read_bytes(), (0, 0, 0)
        for off in range(0x8000, 0x10000, 32):
            rec = data[off:off + 32]
            magic, seq, phase, _, _, _, step = struct.unpack_from("<IIBBBBH", rec)
            if magic == 0x314A544F and zlib.crc32(rec[:28]) == struct.unpack("<I", rec[28:])[0] and seq > best[0]:
                best = (seq, phase, step)
        return best[1:]

    def info(self):
        d = self.link.info(timeout=0.5, tries=40)
        return otalib.show_version(d["version"]), d

    def wait_for(self, want, seconds=30):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            v, d = self.info()
            if want(v, d):
                return v, d
            time.sleep(0.2)
        raise AssertionError(f"timed out; last state {v} {d}")


def package(name, base=None):
    return otalib.make_package((BUILD / f"app-{name}.img").read_bytes(),
                               (BUILD / f"app-{base}.img").read_bytes() if base else None)


def expect_refused(b, pkg, words):
    try:
        b.link.send(pkg)
    except ota.OtaError as e:
        assert words in str(e), e
        return
    raise AssertionError("the device accepted a bad package")


def main():
    with tempfile.TemporaryDirectory() as tmp:
        b = Board(tmp)
        try:
            b.on()
            v, d = b.info()
            assert v == "1.0.0" and d["phase"] == 0
            print("ok   1.0.0 boots")

            delta = package("1.1.0", "1.0.0")
            forged = bytearray(package("1.1.0"))
            forged[48 + 12] ^= 1  # version field inside the signed header
            expect_refused(b, bytes(forged), "signature")
            broken = bytearray(package("1.1.0"))
            broken[-1] ^= 1
            expect_refused(b, bytes(broken), "signed hash")
            expect_refused(b, package("1.0.0"), "not newer")
            assert b.info()[0] == "1.0.0"
            print("ok   forged, corrupted and old packages are refused")

            for name, why in (("1.2.0", "hangs"), ("1.3.0", "fails its self-test")):
                b.link.send(package(name))
                b.link.reset()
                v, d = b.wait_for(lambda v, d: d["last"] == 2)
                assert v == "1.0.0" and otalib.show_version(d["last_version"]) == name and d["phase"] == 0
                print(f"ok   an update that {why} is rolled back")

            b.link.send(delta)
            b.cut_power()  # installed but not swapped yet
            assert b.journal()[0] == PENDING
            pending = (b.dir / "flash.bin").read_bytes()
            steps = set()
            for n in CUTS:  # each time from the same pending update
                (b.dir / "flash.bin").write_bytes(pending)
                (b.dir / "cut_after").write_bytes(struct.pack("<I", n))
                b.on(connect=False)
                b.proc.wait(timeout=20)  # the emulator switches itself off mid-operation
                (b.dir / "cut_after").unlink()
                steps.add(b.journal())
                b.on()
                v, d = b.wait_for(lambda v, d: d["phase"] == 0)
                assert v == "1.1.0" and d["last"] == 1 and d["floor"] == 2, (n, v, d)
                b.cut_power()
            assert {(SWAP, 0), (SWAP, 1), (SWAP, 2)} <= steps, steps
            b.on()
            print(f"ok   delta update ({len(delta)} bytes) survives a power cut at {len(CUTS)} points of the swap")

            expect_refused(b, package("1.0.0"), "not newer")
            b.cut_power()
            flash = bytearray((Path(tmp) / "flash.bin").read_bytes())
            old = (BUILD / "app-1.0.0.img").read_bytes()
            flash[0x20000:0x20000 + len(old)] = old  # attacker writes the old image over SWD
            flash[0x40000:0x60000] = b"\xFF" * 0x20000
            (Path(tmp) / "flash.bin").write_bytes(flash)
            b.on()
            try:
                b.link.info(timeout=0.5, tries=4)
            except ota.OtaError:
                pass
            assert b"no valid image, halted" in b.link.log and b"starting" not in b.link.log
            print("ok   an old signed image below the security floor does not start")
        finally:
            if b.proc and b.proc.poll() is None:
                b.cut_power()


if __name__ == "__main__":
    main()
