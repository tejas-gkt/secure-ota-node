"""The Python encoder against the firmware's C decoder, on random edits."""
import random
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
from otalib import diff  # noqa: E402

tool = sys.argv[1]
rng = random.Random(1)
with tempfile.TemporaryDirectory() as tmp:
    a, b = Path(tmp) / "old", Path(tmp) / "patch"

    def decode(old, patch, size):
        a.write_bytes(old)
        b.write_bytes(patch)
        return subprocess.run([tool, a, b, str(size)], capture_output=True)

    for case in range(60):
        old = bytes(rng.choice(b"\x00\x01\x20\x47\xF0\xB5" + bytes([rng.randrange(256)])) for _ in range(rng.randrange(1, 6000)))
        new = bytearray(old)
        for _ in range(rng.randrange(0, 12)):
            at, k = rng.randrange(len(new) + 1), rng.randrange(1, 200)
            kind = rng.randrange(4)
            if kind == 0:
                new[at:at] = rng.randbytes(k)
            elif kind == 1 and len(new) > k:
                del new[at:at + k]
            elif kind == 2:
                for i in range(at, min(len(new), at + 20 * k), 16):
                    new[i] = (new[i] + k) & 255
            else:
                new += old[:k]
        new = bytes(new) or b"x"
        patch = diff(old, new)
        r = decode(old, patch, len(new))
        assert r.returncode == 0 and r.stdout == new, f"case {case}"
        assert decode(old, patch[:-1], len(new)).returncode == 1, "a truncated patch must be refused"
        for _ in range(3):  # damaged patches: refused or wrong output, never a crash
            bad = bytearray(patch)
            bad[rng.randrange(len(bad))] ^= 1 << rng.randrange(8)
            assert decode(old, bytes(bad), len(new)).returncode in (0, 1)
print("ok   60 random deltas decoded, 60 truncated ones refused, 180 damaged ones handled")
