# Design

## Flash layout (STM32F411CE, 512 KB)

| Address | Size | Sectors | Use |
|---|---|---|---|
| 0x08000000 | 32 KB | 0, 1 | bootloader |
| 0x08008000 | 2 x 16 KB | 2, 3 | journal |
| 0x08010000 | 64 KB | 4 | free for application data |
| 0x08020000 | 128 KB | 5 | slot A, the running image |
| 0x08040000 | 128 KB | 6 | slot B, download and fallback |
| 0x08060000 | 128 KB | 7 | scratch |

## Why swap the slots?

The alternative is to run from either slot. The STM32F411 cannot remap its flash,
so every release would have to be built twice, once per address, and a delta would
have to match the slot in use. Swapping costs a scratch sector and a few seconds
at reset, and in return there is one image, one delta, and a full copy of the old
version to return to.

## The swap

For each sector, with the finished step recorded in the journal after each copy:

1. scratch = B
2. B = A
3. A = scratch

No copy overwrites its own source, so an interrupted copy can be repeated. The
step is recorded only once the copy has been read back and compared. Recording
progress less often breaks this: with one record per sector instead of three, the
power-cut test fails.

## Journal

Records of 32 bytes with a sequence number and a CRC are appended to one of two
sectors. The newest valid one counts. A record torn by a power cut fails its CRC,
which leaves the previous one in force. When a sector is full, the *other* one is
erased, so the newest record always exists somewhere.

## Image and package

```
image    512-byte header | program
header   magic, format, hardware id, version, security version, size, key id,
         SHA-512 of the program, reserved, Ed25519 signature (last 64 bytes)
package  48-byte header | image header | program or patch
```

The receiver checks the signature, hardware, version and base image before it
erases anything. It writes the image header last, so an incomplete slot B never
looks valid. Then it reads the slot back and compares the hash.

## Delta format

`COPY` takes a stretch of the old program and adds a sparse list of byte
differences; `INSERT` adds new bytes. Adding code shifts everything behind it,
which changes many addresses by a few bytes each. Copy-with-differences stores
those cheaply, the idea behind bsdiff.

The patch itself is not signed, so the decoder treats it as hostile and checks
every offset and length. A wrong patch can at worst spoil slot B, which the signed
hash then rejects.

## Threat model

| Attack | Defence |
|---|---|
| Altered or home-made firmware | signature |
| Old, vulnerable release sent again | version must rise; security floor |
| Firmware for another board | hardware id inside the signed header |
| Malformed package or patch | checks before use; sanitizers and random tests |
| Power cut or noise during an update | journal, CRC, repeated steps |
| Update sent during a trial run, to destroy the fallback | refused until confirmed |
| Debug probe or opened device | **not covered** without chip read and write protection |
| Stolen signing key | **not covered**; ship a release listing a new key and drop the old one |
