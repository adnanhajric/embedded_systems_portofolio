CROSS   ?= arm-none-eabi-
CC      := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
SIZE    := $(CROSS)size
GDB     ?= gdb-multiarch

BUILD_DIR := build
SRC_DIR   := src
LD_SCRIPT := linker/mps2_an385.ld

C_SRCS := $(SRC_DIR)/startup.c $(SRC_DIR)/main.c $(SRC_DIR)/uart.c \
          $(SRC_DIR)/scheduler.c $(SRC_DIR)/tasks.c $(SRC_DIR)/sensor_task.c
ASM_SRCS := $(SRC_DIR)/context_switch.s

OBJS := $(C_SRCS:$(SRC_DIR)/%.c=$(BUILD_DIR)/%.o) \
        $(ASM_SRCS:$(SRC_DIR)/%.s=$(BUILD_DIR)/%.o)

MCU_FLAGS := -mcpu=cortex-m3 -mthumb

# 0 = round robin, 1 = static priority (see src/scheduler.h, src/tasks.c)
SCHED_USE_PRIORITY ?= 0

CFLAGS := $(MCU_FLAGS) -std=gnu11 -Wall -Wextra -O0 -g3 \
          -ffreestanding -fno-builtin -fno-common \
          -ffunction-sections -fdata-sections \
          -DSCHED_USE_PRIORITY=$(SCHED_USE_PRIORITY) \
          -I$(SRC_DIR)

LDFLAGS := $(MCU_FLAGS) -T $(LD_SCRIPT) -nostdlib -nostartfiles \
           -Wl,--gc-sections -Wl,-Map=$(BUILD_DIR)/firmware.map

QEMU        ?= qemu-system-arm
QEMU_MACHINE := mps2-an385

UART_PORT ?= 5555

.PHONY: all run run-net debug size clean

all: $(BUILD_DIR)/firmware.elf

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: $(SRC_DIR)/%.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(SRC_DIR)/%.s | $(BUILD_DIR)
	$(CC) $(MCU_FLAGS) -c $< -o $@

$(BUILD_DIR)/firmware.elf: $(OBJS) $(LD_SCRIPT) | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(OBJS) $(LDFLAGS) -o $@

size: $(BUILD_DIR)/firmware.elf
	$(SIZE) $<

# Ctrl-A X to exit qemu with -nographic
run: $(BUILD_DIR)/firmware.elf
	$(QEMU) -M $(QEMU_MACHINE) -cpu cortex-m3 -kernel $< -nographic

# Same as `run`, but UART0 is exposed on a TCP socket instead of only
# stdio, so another process on the host (see project_4/) can connect to
# it. `server` = QEMU listens, `nowait` = don't block boot on a client
# connecting. Ctrl-A X to exit qemu.
run-net: $(BUILD_DIR)/firmware.elf
	$(QEMU) -M $(QEMU_MACHINE) -cpu cortex-m3 -kernel $< -nographic \
		-serial tcp::$(UART_PORT),server,nowait

# Start QEMU halted, waiting for a debugger on :1234; run `make attach`
# in another terminal.
debug: $(BUILD_DIR)/firmware.elf
	$(QEMU) -M $(QEMU_MACHINE) -cpu cortex-m3 -kernel $< -nographic -S -gdb tcp::1234

attach: $(BUILD_DIR)/firmware.elf
	$(GDB) -ex "target remote :1234" $<

clean:
	rm -rf $(BUILD_DIR)
