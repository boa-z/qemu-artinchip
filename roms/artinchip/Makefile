# SPDX-License-Identifier: GPL-2.0-or-later

CROSS_COMPILE ?= riscv64-unknown-elf-
BUILD_DIR ?= .

profiles = d12p-nor d12x-nor d13x-nand d13x-nor d21x-nand d21x-nand-pbp \
	d33x-nand d33x-nor d33x-mmc
images = $(addprefix $(BUILD_DIR)/artinchip-,$(addsuffix -rom.bin,$(profiles)))
rv32 = -march=rv32imac_zifencei -mabi=ilp32
rv64 = -march=rv64imac_zicsr_zifencei -mabi=lp64

.PHONY: all
all: $(images)

.SECONDARY: $(images:.bin=.elf)

$(BUILD_DIR)/artinchip-d12p-nor-rom.elf: ROM_FLAGS = $(rv32) -DARTINCHIP_ROM_D12P -DARTINCHIP_BOOT_NOR=1
$(BUILD_DIR)/artinchip-d12x-nor-rom.elf: ROM_FLAGS = $(rv32) -DARTINCHIP_ROM_D12X -DARTINCHIP_BOOT_NOR=1
$(BUILD_DIR)/artinchip-d13x-nand-rom.elf: ROM_FLAGS = $(rv32) -DARTINCHIP_ROM_D13X
$(BUILD_DIR)/artinchip-d13x-nor-rom.elf: ROM_FLAGS = $(rv32) -DARTINCHIP_ROM_D13X -DARTINCHIP_BOOT_NOR=1
$(BUILD_DIR)/artinchip-d21x-nand-rom.elf: ROM_FLAGS = $(rv64) -DARTINCHIP_ROM_D21X
$(BUILD_DIR)/artinchip-d21x-nand-pbp-rom.elf: ROM_FLAGS = $(rv64) -DARTINCHIP_ROM_D21X -DARTINCHIP_D21X_RUN_PBP
$(filter $(BUILD_DIR)/artinchip-d21x-%,$(images:.bin=.elf)): ROM_LD = d21x.ld
$(filter $(BUILD_DIR)/artinchip-d21x-%,$(images:.bin=.elf)): d21x.ld
$(BUILD_DIR)/artinchip-d33x-nand-rom.elf: ROM_FLAGS = $(rv64) -DARTINCHIP_ROM_D33X
$(BUILD_DIR)/artinchip-d33x-nor-rom.elf: ROM_FLAGS = $(rv64) -DARTINCHIP_ROM_D33X -DARTINCHIP_BOOT_NOR=1
$(BUILD_DIR)/artinchip-d33x-mmc-rom.elf: ROM_FLAGS = $(rv64) -DARTINCHIP_ROM_D33X -DARTINCHIP_BOOT_MMC=1

ROM_LD = boot.ld
$(BUILD_DIR)/artinchip-%-rom.elf: start.S boot.c boot-config.h boot.ld Makefile ../../include/hw/riscv/artinchip_nand_boot.h
	mkdir -p $(BUILD_DIR)
	$(CROSS_COMPILE)gcc $(ROM_FLAGS) -Os -ffreestanding -fno-pie \
		-fno-stack-protector -nostdlib -static -Wl,--build-id=none \
		-T $(ROM_LD) start.S boot.c -o $@

$(BUILD_DIR)/artinchip-%-rom.bin: $(BUILD_DIR)/artinchip-%-rom.elf
	$(CROSS_COMPILE)objcopy -O binary $< $@

$(filter $(BUILD_DIR)/artinchip-d33x-%,$(images:.bin=.elf)): ../../include/hw/riscv/artinchip_d33x_boot.h
