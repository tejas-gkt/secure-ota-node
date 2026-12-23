# make test        host tests (about 15 s on 4 cores)
# make qemu        bootloader and demo releases for the emulator
# make e2e         full update cycle on an emulated Cortex-M3
# make stm32       the same for the STM32F411 "Black Pill"
CC      ?= gcc
CROSS   ?= arm-none-eabi-
PY      ?= python3
BUILD   ?= build
MC      := third_party/monocypher
CORE    := $(wildcard core/*.c) $(MC)/monocypher.c $(MC)/monocypher-ed25519.c
HDRS    := $(wildcard core/*.h boot/*.h port/common/*) $(MC)/monocypher.h
WARN    := -Wall -Wextra -Wshadow
GROUPS_ := unit good delta bad random

all: test qemu stm32

# ---- host ----------------------------------------------------------------
HOSTFLAGS := -std=c11 -g -Icore -Itests -I$(MC) $(WARN)
$(BUILD)/test_core: tests/test_core.c tests/sim_flash.h tests/check.h $(CORE) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) -O2 $(HOSTFLAGS) $< $(CORE) -lm -o $@
$(BUILD)/test_core_san: tests/test_core.c tests/sim_flash.h tests/check.h $(CORE) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) -O1 -fsanitize=address,undefined -fno-sanitize-recover=all $(HOSTFLAGS) $< $(CORE) -lm -o $@
$(BUILD)/patch_tool: tests/patch_tool.c core/delta.c core/delta.h
	@mkdir -p $(BUILD)
	$(CC) -O1 -fsanitize=address,undefined -fno-sanitize-recover=all $(HOSTFLAGS) $< core/delta.c -o $@

test: $(GROUPS_:%=run-%) run-san run-codec
run-%: $(BUILD)/test_core
	./$< $*
run-san: $(BUILD)/test_core_san
	./$< unit
run-codec: $(BUILD)/patch_tool
	$(PY) tests/test_delta.py $(BUILD)/patch_tool

# ---- targets ---------------------------------------------------------------
keys/public_key.h:
	$(PY) tools/keygen.py keys

qemu_CPU   := -mcpu=cortex-m3 -DPORT_QEMU
stm32_CPU  := -mcpu=cortex-m4 -mfloat-abi=soft
qemu_DIR   := port/qemu
stm32_DIR  := port/stm32f411
qemu_HW    := 0x385
stm32_HW   := 0x411
TARGETFLAGS := -std=gnu11 -mthumb -Os -g -ffunction-sections -fdata-sections -ffreestanding \
	-Icore -Iboot -Iport/common -Ikeys -I$(MC) $(WARN) -Wno-pedantic \
	-nostartfiles --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections -Lport/common

# $(call elf,port,name,linker script,main file,defines)
define elf
$(BUILD)/$(1)/$(2).elf: $(4) $($(1)_DIR)/port.c $($(1)_DIR)/$(3) $(CORE) $(HDRS) keys/public_key.h
	@mkdir -p $(BUILD)/$(1)
	$(CROSS)gcc $($(1)_CPU) $(TARGETFLAGS) $(5) -T $($(1)_DIR)/$(3) $(4) $($(1)_DIR)/port.c port/common/cortex_m.c $(CORE) -o $$@
	$(CROSS)size $$@
$(BUILD)/$(1)/$(2).bin: $(BUILD)/$(1)/$(2).elf
	$(CROSS)objcopy -O binary $$< $$@
endef
# $(call release,port,version,security,behaviour,blink ms)
define release
$(call elf,$(1),app-$(2),app.ld,app/main.c,-DAPP_NAME='"demo $(2)"' -DAPP_BEHAVIOUR=$(4) -DBLINK_MS=$(5))
$(BUILD)/$(1)/app-$(2).img: $(BUILD)/$(1)/app-$(2).bin
	$(PY) tools/ota.py sign $$< --version $(2) --security $(3) --hw $($(1)_HW) -o $$@
endef
define port
$(call elf,$(1),boot,boot.ld,boot/main.c,)
$(call release,$(1),1.0.0,1,0,500)
$(call release,$(1),1.1.0,2,0,100)
$(call release,$(1),1.2.0,2,1,100)
$(call release,$(1),1.3.0,2,2,100)
$(BUILD)/$(1)/flash.bin: $(BUILD)/$(1)/boot.bin $(BUILD)/$(1)/app-1.0.0.img
	$(PY) tools/ota.py flash-image --boot $(BUILD)/$(1)/boot.bin --app $(BUILD)/$(1)/app-1.0.0.img -o $$@
$(1): $(BUILD)/$(1)/flash.bin $(BUILD)/$(1)/app-1.1.0.img $(BUILD)/$(1)/app-1.2.0.img $(BUILD)/$(1)/app-1.3.0.img
	$(PY) tools/ota.py pack $(BUILD)/$(1)/app-1.1.0.img -o $(BUILD)/$(1)/full-1.1.0.pkg
	$(PY) tools/ota.py pack $(BUILD)/$(1)/app-1.1.0.img --base $(BUILD)/$(1)/app-1.0.0.img -o $(BUILD)/$(1)/delta-1.0.0-1.1.0.pkg
endef
$(eval $(call port,qemu))
$(eval $(call port,stm32))

e2e: qemu
	$(PY) tests/test_qemu.py $(BUILD)/qemu

clean:
	rm -rf $(BUILD)

.PHONY: all test run-san run-codec qemu stm32 e2e clean
.SECONDARY:
