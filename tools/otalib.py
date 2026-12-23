"""Image and package formats, mirroring core/image.h and core/receiver.h."""
import hashlib
import struct

HDR_SIZE, SIG_OFFSET = 512, 448
IMAGE_MAGIC, PKG_MAGIC = 0x4D49544F, 0x5041544F
FULL, DELTA = 0, 1


def parse_version(s):
    major, minor, patch = (int(x) for x in s.split("."))
    if not (0 <= major < 256 and 0 <= minor < 256 and 0 <= patch < 65536):
        raise ValueError(f"version out of range: {s}")
    return major << 24 | minor << 16 | patch


def show_version(v):
    return f"{v >> 24}.{v >> 16 & 255}.{v & 65535}"


def make_image(program, version, security, hw_id, key, key_id=1):
    head = struct.pack("<IHHIIIIII", IMAGE_MAGIC, 1, HDR_SIZE, hw_id, version, security,
                       len(program), key_id, 0) + hashlib.sha512(program).digest()
    head = head.ljust(SIG_OFFSET, b"\0")
    return head + key.sign(head) + program


def split_image(image):
    """(header, program, fields) of a signed image file."""
    f = struct.unpack_from("<IHHIIIIII", image)
    if f[0] != IMAGE_MAGIC:
        raise ValueError("not a signed image")
    fields = dict(hw_id=f[3], version=f[4], security=f[5], size=f[6], hash=image[32:96])
    program = image[HDR_SIZE:HDR_SIZE + f[6]]
    if hashlib.sha512(program).digest() != fields["hash"]:
        raise ValueError("image is damaged: hash mismatch")
    return image[:HDR_SIZE], program, fields


def make_package(new_image, base_image=None):
    header, program, _ = split_image(new_image)
    if base_image is None:
        return struct.pack("<IIII32x", PKG_MAGIC, FULL, len(program), 0) + header + program
    _, old, base = split_image(base_image)
    patch = diff(old, program)
    assert apply_patch(old, patch) == program
    return (struct.pack("<IIII32s", PKG_MAGIC, DELTA, len(patch), len(old), base["hash"][:32])
            + header + patch)


# ---- delta patches (format: core/delta.h) -----------------------------------
SEED = 8


def _varint(v):
    out = bytearray()
    while v > 127:
        out.append(v & 127 | 128)
        v >>= 7
    out.append(v)
    return bytes(out)


def _extend(old, o, new, n):
    """Longest stretch from (o, n) worth copying, tolerating changed bytes: after
    an insertion most code is the same except for shifted addresses."""
    limit = min(len(old) - o, len(new) - n)
    score = best = best_len = 0
    for i in range(limit):
        score += 1 if old[o + i] == new[n + i] else -1
        if score > best:
            best, best_len = score, i + 1
        elif score < best - 24:
            break
    return best, best_len


def diff(old, new):
    index = {}
    for i in range(len(old) - SEED + 1):
        index.setdefault(old[i:i + SEED], []).append(i)
    out, pending, pos, n = bytearray(), bytearray(), 0, 0

    def flush():
        if pending:
            out.append(2)
            out.extend(_varint(len(pending)) + pending)
            pending.clear()

    while n < len(new):
        # Prefer continuing where the last copy stopped: seeking costs bytes.
        candidates = [pos] + index.get(new[n:n + SEED], [])[:32]
        (score, length), at = max(((_extend(old, c, new, n), -k) for k, c in enumerate(candidates)))
        at = candidates[-at]
        if score < 8:
            pending.append(new[n])
            n += 1
            continue
        flush()
        seek = at - pos
        out.append(1)
        out.extend(_varint(seek << 1 if seek >= 0 else (-seek << 1) - 1) + _varint(length))
        i = 0
        while i < length:
            z = i
            while z < length and old[at + z] == new[n + z]:
                z += 1
            j = z
            # A single equal byte inside a changed run is cheaper to include.
            while j < length and not (old[at + j:at + j + 2] == new[n + j:n + j + 2] or
                                      (j == length - 1 and old[at + j] == new[n + j])):
                j += 1
            out.extend(_varint(z - i) + _varint(j - z))
            out.extend((new[n + k] - old[at + k]) & 255 for k in range(z, j))
            i = j
        pos = at + length
        n += length
    flush()
    out.append(0)
    return bytes(out)


def apply_patch(old, patch):
    out, pos, i = bytearray(), 0, 0

    def number():
        nonlocal i
        v = shift = 0
        while True:
            b = patch[i]
            i += 1
            v |= (b & 127) << shift
            shift += 7
            if b < 128:
                return v

    while True:
        op = patch[i]
        i += 1
        if op == 0:
            return bytes(out)
        if op == 2:
            k = number()
            out += patch[i:i + k]
            i += k
            continue
        z = number()
        pos += z >> 1 if z % 2 == 0 else -(z + 1 >> 1)
        left = number()
        while left:
            zeros, lits = number(), number()
            out += old[pos:pos + zeros]
            pos += zeros
            out += bytes((old[pos + k] + patch[i + k]) & 255 for k in range(lits))
            pos += lits
            i += lits
            left -= zeros + lits
