# Secure firmware updates for low-cost nodes

A bootloader and update system for small Cortex-M boards, written for the
STM32F411 "Black Pill". An update must be signed, can be sent as a small delta,
survives a power cut at any moment, and is undone if the new firmware does not
prove that it works.

| Property | How |
|---|---|
| Authenticated | Ed25519 signature over the image header, which holds a SHA-512 of the program. Checked before installing and at every boot |
| Rollback-safe | the new image gets three starts to confirm itself; otherwise the old one is swapped back |
| Power-cut-safe | a journal in flash records each finished step; an interrupted step is repeated |
| No downgrades | the version must rise, and a security floor blocks revoked releases even if written directly to flash |
| Incremental | a delta patch is decoded as it arrives, straight into the second slot |
| Small | the bootloader takes 14 KB of the 32 KB reserved for it |

```
        download            reset              self-test passes
 IDLE ------------> PENDING ------> SWAP ---> TESTING ----------> IDLE (new)
                                                 |
                                                 | three starts without
                                                 v confirmation, or damaged
                                              REVERT -----------> IDLE (old)
```

## Status

| Part | State |
|---|---|
| Portable core | tested on a PC with simulated flash that tears writes and erases |
| Bootloader, application and serial protocol | run as Cortex-M3 binaries in the QEMU emulator, including watchdog resets |
| STM32F411 port | compiles; boots and starts the signed application in QEMU's similar STM32F405 machine. Its **flash driver, watchdog and LED have not been run on hardware** |

## Test results

- **Power cut at every point.** A simulated device goes through a whole update
  while power fails at flash operation 1, then 2, and so on: 4034 points for a
  good update and the same for a delta, 7086 for a bad update that has to be
  rolled back. It ran a valid image after every cut and always ended in the right
  state. 3000 more runs with up to 12 random cuts each passed too.
- **In the emulator.** Forged, corrupted and old packages are
  refused. An update that hangs and one that fails its self-test are both rolled
  back. A delta update survives cuts at 16 points of the swap.
- **Hostile patches.** One million random patches ran against the decoder with
  address and undefined-behaviour sanitizers and never read or wrote out of range.

Delta sizes for the 16 KB demo application, signed header included:

| Change | Full | Delta |
|---|---|---|
| version text and a constant | 16.3 KB | 1.1 KB |
| a new function added in the middle | 16.5 KB | 2.0 KB |

## Try it without hardware

On Ubuntu or Debian:

```sh
sudo apt install build-essential qemu-system-arm gcc-arm-none-eabi libnewlib-arm-none-eabi
pip install -r tools/requirements.txt
make -j4 test
make -j4 qemu && make e2e
```

The first target build creates a signing key in `keys/`, which is git-ignored.
**Back up `keys/private_key.pem` and never commit it.** Without it you cannot
update devices in the field; with it, anyone can.

To drive the emulated board by hand:

```sh
cd build/qemu
qemu-system-arm -M mps2-an385 -display none -monitor none -kernel boot.elf \
    -semihosting-config enable=on,target=native -serial tcp::5555,server=on,wait=off &
cd ../..
python3 tools/ota.py info --port socket://localhost:5555
python3 tools/ota.py send build/qemu/delta-1.0.0-1.1.0.pkg --port socket://localhost:5555
```

## On an STM32F411 Black Pill

| Connection | Pin |
|---|---|
| USB-serial adapter RX | PA9 |
| USB-serial adapter TX | PA10 |
| GND | GND |
| ST-Link | SWDIO, SWCLK, GND, 3V3 |

**1. Build and flash the first image over SWD**

```sh
make -j4 stm32
st-flash write build/stm32/flash.bin 0x08000000
```

`flash.bin` is the full 512 KB: bootloader, application 1.0.0 and an empty journal.

**2. Look at it and update it**

```sh
python3 tools/ota.py info --port /dev/ttyUSB0
python3 tools/ota.py send build/stm32/delta-1.0.0-1.1.0.pkg --port /dev/ttyUSB0
```

The LED blinks slowly on 1.0.0 and fast on 1.1.0.

**3. Try to break it**

```sh
python3 tools/ota.py pack build/stm32/app-1.2.0.img -o hang.pkg    # hangs at start
python3 tools/ota.py send hang.pkg --port /dev/ttyUSB0 --no-reset
```

Reset the board and wait for three watchdog periods of about 16 s each; `info`
should then report the update as reverted. Send a good update as well and pull the
power during the swap, several times.

## Release your own firmware

```sh
python3 tools/ota.py sign app.bin --version 1.4.0 --security 2 --hw 0x411 -o app-1.4.0.img
python3 tools/ota.py pack app-1.4.0.img --base app-1.3.0.img -o update.pkg
```

- Link the application at `0x08020200` (see `port/stm32f411/app.ld`).
- Call `boot_confirm()` only after a real self-test, and feed the watchdog.
- Keep every released `.img`: it is the base for later deltas.
- Raise `--security` only when older releases must never run again.

## Limits

- **The bootloader is not locked by default.** Someone with an SWD probe can replace
  it. For a product, set read protection and write-protect sectors 0 and 1; read
  ST's manual first, because the highest protection level is permanent.
- The security floor is stored in ordinary flash. It stops remote downgrades, not
  someone who can erase the chip.
- Updates are signed, not encrypted. Anyone who sees one can read it.
- An interrupted download starts again from the beginning.
- If neither slot holds a valid image the bootloader stops, and SWD is needed.
- The bootloader itself cannot be updated remotely.

## Layout

```
core/          image check, journal, boot decisions, delta decoder, receiver, protocol
boot/, app/    bootloader and demo application
port/          start-up code, QEMU and STM32F411 hardware access
tools/         key generation, signing, packaging, sending
tests/         power-cut simulator, delta tests, emulator test
third_party/   Monocypher 4.0.2 (Ed25519, SHA-512)
docs/DESIGN.md formats, swap procedure, threat model
```

MIT licensed; Monocypher keeps its own licence.
