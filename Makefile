# Makefile for x86 bare metal OS

# Override TOOLCHAIN_PATH when the cross tools live somewhere else.
TOOLCHAIN_PATH ?= $(HOME)/opt/cross/bin:$(HOME)/opt/bin
export TOOLCHAIN_PATH
export PATH := $(TOOLCHAIN_PATH):$(PATH)

CC = i686-elf-gcc
OBJCOPY = i686-elf-objcopy
NASM = nasm
QEMU = qemu-system-i386

BUILD_DIR = build
BOOT_DIR = boot
KERNEL_DIR = kernel
USER_DIR = user

# The disk `make run` boots. It lives outside build/ so that neither a build, a
# test, nor `make clean` can touch it; scripts/guest_disk.sh enforces that.
DISK ?= disk.img
# Take DISK literally: were make or the shell to expand part of a name, a command
# would act on another disk. QEMU needs commas doubled, and a full path so that a
# colon does not look like a protocol.
override DISK := $(value DISK)
export DISK
QEMU_DISK = $$(realpath -- "$$DISK" | sed 's/,/,,/g')
KERNEL_LOG ?= $(BUILD_DIR)/kernel.log

KERNEL_DEFINES ?=
# Any *_SELFTEST build keeps its root on the ramdisk and skips userland.
SELFTEST_FLAG = $(if $(findstring _SELFTEST,$(KERNEL_DEFINES)),-DKERNEL_SELFTEST)
# Let the linker remove unused functions and objects from each static image.
SECTION_CFLAGS = -ffunction-sections -fdata-sections
SECTION_LDFLAGS = -Wl,--gc-sections
CFLAGS = $(SECTION_CFLAGS) -ffreestanding -fno-builtin -fno-stack-protector \
         -fno-pic -fno-pie -Wall -Wextra -Iinclude -MMD -MP $(KERNEL_DEFINES) $(SELFTEST_FLAG) -c
LDFLAGS = -T linker.ld -ffreestanding -nostdlib -Wl,--build-id=none
LIBS = -lgcc
STAGE2_RESERVED_SECTORS = 32
KERNEL_LBA_START = 33
# Disk layout: MBR, stage 2, kernel, then the SimpleFS root partition.
FS_PARTITION_TYPE = 0x7F
FS_PARTITION_LBA = 2048
FS_PARTITION_SECTORS = 16384
IMAGE_SECTORS = $(shell echo $$(( $(FS_PARTITION_LBA) + $(FS_PARTITION_SECTORS) )))

BOOT_BIN = $(BUILD_DIR)/boot.bin
STAGE2_BIN = $(BUILD_DIR)/stage2.bin
BOOT_CONFIG = $(BUILD_DIR)/boot_config.inc
KERNEL_ENTRY_OBJ = $(BUILD_DIR)/entry.o
ISR_OBJ = $(BUILD_DIR)/isr.o
KERNEL_OBJ = $(BUILD_DIR)/kernel.o
VGA_OBJ = $(BUILD_DIR)/vga.o
SERIAL_OBJ = $(BUILD_DIR)/serial.o
STRING_OBJ = $(BUILD_DIR)/string.o
IDT_OBJ = $(BUILD_DIR)/idt.o
KEYBOARD_OBJ = $(BUILD_DIR)/keyboard.o
TIMER_OBJ = $(BUILD_DIR)/timer.o
E820_OBJ = $(BUILD_DIR)/e820.o
MEMORY_OBJ = $(BUILD_DIR)/memory.o
FRAME_OBJ = $(BUILD_DIR)/frame.o
ALLOCATOR_OBJ = $(BUILD_DIR)/allocator.o
RAMDISK_OBJ = $(BUILD_DIR)/ramdisk.o
SIMPLEFS_OBJ = $(BUILD_DIR)/simplefs.o
VFS_OBJ = $(BUILD_DIR)/vfs.o
ELF_OBJ = $(BUILD_DIR)/elf.o
SHELL_OBJ = $(BUILD_DIR)/shell.o
GDT_OBJ = $(BUILD_DIR)/gdt.o
PAGING_OBJ = $(BUILD_DIR)/paging.o
VM_OBJ = $(BUILD_DIR)/vm.o
UACCESS_OBJ = $(BUILD_DIR)/uaccess.o
TSS_OBJ = $(BUILD_DIR)/tss.o
SYSCALL_OBJ = $(BUILD_DIR)/syscall.o
PROCESS_OBJ = $(BUILD_DIR)/process.o
SCHEDULER_OBJ = $(BUILD_DIR)/scheduler.o
USERMODE_OBJ = $(BUILD_DIR)/usermode.o
PIPE_OBJ = $(BUILD_DIR)/pipe.o
ATA_OBJ = $(BUILD_DIR)/ata.o
PARTITION_OBJ = $(BUILD_DIR)/partition.o
CONSOLE_OBJ = $(BUILD_DIR)/console.o
POWER_OBJ = $(BUILD_DIR)/power.o
USERLAND_OBJ = $(BUILD_DIR)/userland.o
KERNEL_OBJECTS = $(KERNEL_ENTRY_OBJ) $(ISR_OBJ) $(KERNEL_OBJ) $(VGA_OBJ) $(SERIAL_OBJ) $(STRING_OBJ) $(IDT_OBJ) $(KEYBOARD_OBJ) $(TIMER_OBJ) $(E820_OBJ) $(MEMORY_OBJ) $(FRAME_OBJ) $(ALLOCATOR_OBJ) $(RAMDISK_OBJ) $(SIMPLEFS_OBJ) $(VFS_OBJ) $(ELF_OBJ) $(GDT_OBJ) $(PAGING_OBJ) $(VM_OBJ) $(UACCESS_OBJ) $(TSS_OBJ) $(SYSCALL_OBJ) $(PROCESS_OBJ) $(SCHEDULER_OBJ) $(USERMODE_OBJ) $(PIPE_OBJ) $(ATA_OBJ) $(PARTITION_OBJ) $(CONSOLE_OBJ) $(POWER_OBJ) $(USERLAND_OBJ) $(BUILD_DIR)/ne2000.o $(BUILD_DIR)/net.o $(SHELL_OBJ)

# Every program is user/<name>.c linked with the small runtime in user/lib.
USER_PROGRAMS = init sh ls cat echo wc rm cp hexdump ps kill sleep free uptime crash usertests leaks id chmod runas udp paint
USER_BUILD = $(BUILD_DIR)/user
USER_ELFS = $(addprefix $(USER_BUILD)/,$(USER_PROGRAMS))
USER_LIB_OBJS = $(USER_BUILD)/crt0.o $(USER_BUILD)/ulib.o $(USER_BUILD)/heap.o
USER_CFLAGS = $(SECTION_CFLAGS) -std=gnu11 -Os -ffreestanding -fno-builtin -fno-stack-protector \
              -fno-pic -fno-pie -mno-sse -mno-mmx -msoft-float -Wall -Wextra -Werror \
              -Iinclude -I$(USER_DIR)/lib -MMD -MP
USER_LDFLAGS = -T $(USER_DIR)/lib/user.ld -ffreestanding -nostdlib \
               -Wl,--build-id=none -Wl,-z,max-page-size=4096 -s
ROOT_FILES = $(USER_DIR)/root/readme.txt
FS_IMG = $(BUILD_DIR)/root.img
KERNEL_ELF = $(BUILD_DIR)/kernel.elf
KERNEL_BIN = $(BUILD_DIR)/kernel.bin
KERNEL_DEFINES_STAMP = $(BUILD_DIR)/kernel_defines.stamp
USER_FLAGS_STAMP = $(BUILD_DIR)/user_flags.stamp
OS_IMG = $(BUILD_DIR)/os.img

all: guard-paths $(OS_IMG)

# A half-written file would look up to date to the next make.
.DELETE_ON_ERROR:

guard-paths:
	@test "$(BUILD_DIR)" = "build" || { echo "ERROR: BUILD_DIR must be build"; exit 1; }
	@test "$(OS_IMG)" = "build/os.img" || { echo "ERROR: OS_IMG must be build/os.img"; exit 1; }
	@test -n "$(BUILD_DIR)" || { echo "ERROR: BUILD_DIR is empty"; exit 1; }
	@test -n "$(OS_IMG)" || { echo "ERROR: OS_IMG is empty"; exit 1; }
	@test "$(STAGE2_RESERVED_SECTORS)" = "32" || { echo "ERROR: STAGE2_RESERVED_SECTORS must be 32"; exit 1; }
	@test "$(KERNEL_LBA_START)" = "33" || { echo "ERROR: KERNEL_LBA_START must be 33"; exit 1; }

# Invalidate old objects when the compiler or linker flags change. Keep the
# stamps separate so a kernel selftest does not invalidate user programs.
$(KERNEL_DEFINES_STAMP): export BUILD_FLAGS = $(CC) $(CFLAGS) $(LDFLAGS) $(SECTION_LDFLAGS) $(LIBS)
$(USER_FLAGS_STAMP): export BUILD_FLAGS = $(CC) $(USER_CFLAGS) $(USER_LDFLAGS) $(SECTION_LDFLAGS) $(LIBS) $(USER_PROGRAMS)

$(KERNEL_DEFINES_STAMP) $(USER_FLAGS_STAMP): FORCE | guard-paths
	@mkdir -p $(BUILD_DIR)
	@set -e; tmp="$@.tmp"; \
	printf '%s\n' "$$BUILD_FLAGS" > "$$tmp"; \
	if [ ! -f "$@" ] || ! cmp -s "$$tmp" "$@"; then \
		mv "$$tmp" "$@"; \
	else \
		rm "$$tmp"; \
	fi

$(BOOT_CONFIG): $(KERNEL_BIN) Makefile | guard-paths
	@mkdir -p $(BUILD_DIR)
	@sectors=$$((($$(wc -c < $(KERNEL_BIN)) + 511) / 512)); \
	if [ "$$sectors" -lt 1 ]; then sectors=1; fi; \
	if [ $$(( $(KERNEL_LBA_START) + $$sectors )) -gt "$(FS_PARTITION_LBA)" ]; then \
		echo "ERROR: image requires $$(( $(KERNEL_LBA_START) + $$sectors )) sectors; the root partition starts at $(FS_PARTITION_LBA)"; \
		exit 1; \
	fi; \
	printf 'STAGE2_LOAD_SECTORS equ %s\n' "$(STAGE2_RESERVED_SECTORS)" > $@; \
	printf 'KERNEL_LBA_START equ %s\n' "$(KERNEL_LBA_START)" >> $@; \
	printf 'KERNEL_SECTORS equ %s\n' "$$sectors" >> $@; \
	printf 'FS_PARTITION_TYPE equ %s\n' "$(FS_PARTITION_TYPE)" >> $@; \
	printf 'FS_PARTITION_LBA equ %s\n' "$(FS_PARTITION_LBA)" >> $@; \
	printf 'FS_PARTITION_SECTORS equ %s\n' "$(FS_PARTITION_SECTORS)" >> $@

$(BOOT_BIN): $(BOOT_DIR)/boot.asm $(BOOT_CONFIG)
	@mkdir -p $(BUILD_DIR)
	$(NASM) -I$(BUILD_DIR)/ -f bin $< -o $@
	@size=$$(wc -c < $@); \
	if [ "$$size" -ne 512 ]; then \
		echo "ERROR: boot.bin must be exactly 512 bytes, got $$size"; \
		exit 1; \
	fi

$(STAGE2_BIN): $(BOOT_DIR)/stage2.asm $(BOOT_CONFIG)
	@mkdir -p $(BUILD_DIR)
	$(NASM) -I$(BUILD_DIR)/ -f bin $< -o $@
	@size=$$(wc -c < $@); \
	limit=$$(( $(STAGE2_RESERVED_SECTORS) * 512 )); \
	if [ "$$size" -gt "$$limit" ]; then \
		echo "ERROR: stage2.bin must fit in $(STAGE2_RESERVED_SECTORS) sectors ($$limit bytes), got $$size"; \
		exit 1; \
	fi

$(KERNEL_ENTRY_OBJ): $(KERNEL_DIR)/entry.asm
	@mkdir -p $(BUILD_DIR)
	$(NASM) -f elf32 $< -o $@

$(ISR_OBJ): $(KERNEL_DIR)/isr.asm
	@mkdir -p $(BUILD_DIR)
	$(NASM) -f elf32 $< -o $@

$(KERNEL_OBJ): $(KERNEL_DIR)/kernel.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(VGA_OBJ): $(KERNEL_DIR)/vga.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(SERIAL_OBJ): $(KERNEL_DIR)/serial.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(STRING_OBJ): $(KERNEL_DIR)/string.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(IDT_OBJ): $(KERNEL_DIR)/idt.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(KEYBOARD_OBJ): $(KERNEL_DIR)/keyboard.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(TIMER_OBJ): $(KERNEL_DIR)/timer.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(E820_OBJ): $(KERNEL_DIR)/e820.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(MEMORY_OBJ): $(KERNEL_DIR)/memory.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(FRAME_OBJ): $(KERNEL_DIR)/frame.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(ALLOCATOR_OBJ): $(KERNEL_DIR)/allocator.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(RAMDISK_OBJ): $(KERNEL_DIR)/ramdisk.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(SIMPLEFS_OBJ): $(KERNEL_DIR)/simplefs.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(VFS_OBJ): $(KERNEL_DIR)/vfs.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(ELF_OBJ): $(KERNEL_DIR)/elf.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(GDT_OBJ): $(KERNEL_DIR)/gdt.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(PAGING_OBJ): $(KERNEL_DIR)/paging.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@


$(VM_OBJ): $(KERNEL_DIR)/vm.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(UACCESS_OBJ): $(KERNEL_DIR)/uaccess.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(TSS_OBJ): $(KERNEL_DIR)/tss.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(SYSCALL_OBJ): $(KERNEL_DIR)/syscall.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(PROCESS_OBJ): $(KERNEL_DIR)/process.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(SCHEDULER_OBJ): $(KERNEL_DIR)/scheduler.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(PIPE_OBJ): $(KERNEL_DIR)/pipe.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(USERMODE_OBJ): $(KERNEL_DIR)/usermode.asm
	@mkdir -p $(BUILD_DIR)
	$(NASM) -f elf32 $< -o $@

$(ATA_OBJ) $(PARTITION_OBJ) $(CONSOLE_OBJ) $(POWER_OBJ) $(USERLAND_OBJ): $(BUILD_DIR)/%.o: $(KERNEL_DIR)/%.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(USER_BUILD)/crt0.o: $(USER_DIR)/lib/crt0.asm
	@mkdir -p $(USER_BUILD)
	$(NASM) -f elf32 $< -o $@

$(USER_BUILD)/ulib.o $(USER_BUILD)/heap.o: $(USER_BUILD)/%.o: $(USER_DIR)/lib/%.c $(USER_FLAGS_STAMP)
	@mkdir -p $(USER_BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(USER_BUILD)/%.o: $(USER_DIR)/%.c $(USER_FLAGS_STAMP)
	@mkdir -p $(USER_BUILD)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(USER_ELFS): $(USER_BUILD)/%: $(USER_BUILD)/%.o $(USER_LIB_OBJS) $(USER_DIR)/lib/user.ld
	$(CC) $(USER_LDFLAGS) $(SECTION_LDFLAGS) $(USER_LIB_OBJS) $< $(LIBS) -o $@

$(FS_IMG): Makefile tools/simplefs.py $(USER_ELFS) $(ROOT_FILES)
	python3 tools/simplefs.py create --sectors $(FS_PARTITION_SECTORS) $@ $(USER_ELFS) $(ROOT_FILES)

$(BUILD_DIR)/ne2000.o $(BUILD_DIR)/net.o: $(BUILD_DIR)/%.o: $(KERNEL_DIR)/%.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(SHELL_OBJ): $(KERNEL_DIR)/shell.c $(KERNEL_DEFINES_STAMP)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $< -o $@

$(KERNEL_ELF): $(KERNEL_OBJECTS) linker.ld
	$(CC) $(LDFLAGS) $(SECTION_LDFLAGS) $(KERNEL_OBJECTS) $(LIBS) -o $@

$(KERNEL_BIN): $(KERNEL_ELF)
	$(OBJCOPY) -O binary $< $@

# Renamed into place, so that no launch copies a half-built image and a hard link
# to the old one keeps its contents.
$(OS_IMG): $(BOOT_BIN) $(STAGE2_BIN) $(KERNEL_BIN) $(FS_IMG) | guard-paths
	@set -e; tmp="$@.$$$$.tmp"; trap 'rm -f "$$tmp"' EXIT; \
	dd if=/dev/zero of="$$tmp" bs=512 count=$(IMAGE_SECTORS) status=none; \
	dd if="$(BOOT_BIN)" of="$$tmp" bs=512 count=1 conv=notrunc status=none; \
	dd if="$(STAGE2_BIN)" of="$$tmp" bs=512 seek=1 conv=notrunc status=none; \
	dd if="$(KERNEL_BIN)" of="$$tmp" bs=512 seek=$(KERNEL_LBA_START) conv=notrunc status=none; \
	dd if="$(FS_IMG)" of="$$tmp" bs=512 seek=$(FS_PARTITION_LBA) conv=notrunc status=none; \
	mv "$$tmp" "$@"; \
	echo "Built $@"

guest-disk: $(OS_IMG)
	@bash scripts/guest_disk.sh prepare "$(OS_IMG)" "$$DISK" "$(FS_PARTITION_LBA)"

upgrade-disk: $(OS_IMG)
	@bash scripts/guest_disk.sh upgrade "$(OS_IMG)" "$$DISK" "$(FS_PARTITION_LBA)" $(USER_PROGRAMS)

reset-disk: guard-paths
	@bash scripts/guest_disk.sh reset "$(BUILD_DIR)" "$$DISK"

run: guest-disk
	$(QEMU) -nic none -drive file="$(QEMU_DISK)",format=raw -m 512M -no-reboot

run-serial: guest-disk
	$(QEMU) -nic none -drive file="$(QEMU_DISK)",format=raw -m 512M -serial file:"$(KERNEL_LOG)" -serial mon:stdio -display none -no-reboot

test: test-boot test-shell

test-deep: test-foundations test-link test-ata-read test-user-heap test-network test-graphics test-marker-surface test-syscall test-exception test-exception-div0 test-exception-gpf test-exception-pagefault test-scheduler test-paging test-memory test-usermode test-timer test-timer-preemption test-allocator test-address-space test-syscall-negative test-syscall-file test-elf-loader test-process-syscall test-process-lifecycle test-exec-args test-process-fd test-e820-frame test-ramdisk test-vfs test-scheduler-safety test-vm test-ipc test-shell-io test-userland test-simplefs test-guest-disk

HOST_CC ?= gcc

.PHONY: run-pair test-network
run-pair: all
	@python3 -B scripts/guest_pair.py "$(QEMU)"

test-network: all
	@$(HOST_CC) -std=gnu11 -ffreestanding -fno-builtin -Wall -Wextra -Werror -g -no-pie \
		-fsanitize=address,undefined -fno-sanitize-recover=all -iquote include \
		scripts/net_host.c -o $(BUILD_DIR)/net_host
	@$(BUILD_DIR)/net_host
	@QEMU="$(QEMU)" bash scripts/network_test.sh

.PHONY: inventory test-foundations test-ata-read
test-ata-read: guard-paths
	@mkdir -p $(BUILD_DIR)
	@$(HOST_CC) -std=gnu11 -Wall -Wextra -Werror -Iinclude -g -no-pie \
		-fsanitize=address,undefined -fno-sanitize-recover=all \
		scripts/ata_read_test.c -o $(BUILD_DIR)/ata_read_test
	@$(BUILD_DIR)/ata_read_test

inventory: all
	@python3 -B tools/build_inventory.py > build/os.cdx.json.tmp && mv build/os.cdx.json.tmp build/os.cdx.json

test-foundations: inventory
	@python3 -B scripts/foundations_test.py
	@python3 -B tools/rank_designs.py

# Keep the host fixture address representable by the 32-bit brk ABI.
.PHONY: test-user-heap
test-user-heap: guard-paths
	@mkdir -p $(BUILD_DIR)
	@$(HOST_CC) -std=gnu11 -ffreestanding -Wall -Wextra -Werror -g \
		-fno-pie -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all \
		-iquote include scripts/user_heap_test.c user/lib/heap.c -o $(BUILD_DIR)/user_heap_test
	@$(BUILD_DIR)/user_heap_test

# Relink the same objects without collection to isolate its footprint effect.
test-link: all
	@set -e; control="$(BUILD_DIR)/link-control"; mkdir -p "$$control"; \
	$(CC) $(LDFLAGS) $(KERNEL_OBJECTS) $(LIBS) -o "$$control/kernel.elf"; \
	$(OBJCOPY) -O binary "$$control/kernel.elf" "$$control/kernel.bin"; \
	for name in $(USER_PROGRAMS); do \
		$(CC) $(USER_LDFLAGS) $(USER_LIB_OBJS) "$(USER_BUILD)/$$name.o" $(LIBS) \
			-o "$$control/$$name"; \
	done
	@python3 -B scripts/link_test.py $(BUILD_DIR) $(USER_PROGRAMS)

test-boot: $(OS_IMG)
	@bash scripts/boot_test.sh

test-shell: $(OS_IMG)
	@bash scripts/shell_test.sh

test-marker-surface:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_MARKER_SURFACE_SELFTEST
	@bash scripts/marker_surface_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-syscall:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_SYSCALL_ABI_SELFTEST
	@bash scripts/syscall_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-exception:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_EXCEPTION_SELFTEST
	@EXCEPTION_VECTOR=6 bash scripts/exception_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-exception-div0:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_EXCEPTION_DIV0_SELFTEST
	@EXCEPTION_VECTOR=0 bash scripts/exception_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-exception-gpf:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_EXCEPTION_GPF_SELFTEST
	@EXCEPTION_VECTOR=13 bash scripts/exception_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-exception-pagefault:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_EXCEPTION_PAGEFAULT_SELFTEST
	@EXCEPTION_VECTOR=14 bash scripts/exception_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-scheduler:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_SCHEDULER_SELFTEST
	@bash scripts/scheduler_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-paging:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_PAGING_SELFTEST
	@bash scripts/paging_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-memory:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_MEMORY_SELFTEST
	@bash scripts/memory_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-usermode:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_USERMODE_SELFTEST
	@bash scripts/usermode_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-timer:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_TIMER_SELFTEST
	@bash scripts/timer_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-timer-preemption:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_TIMER_PREEMPTION_SELFTEST
	@bash scripts/timer_preemption_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-allocator:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_ALLOCATOR_SELFTEST
	@bash scripts/allocator_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-address-space:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_ADDRESS_SPACE_SELFTEST
	@bash scripts/address_space_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-syscall-negative:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_SYSCALL_NEGATIVE_SELFTEST
	@bash scripts/syscall_negative_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-syscall-file:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_SYSCALL_FILE_SELFTEST
	@bash scripts/syscall_file_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-elf-loader:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_ELF_LOADER_SELFTEST
	@bash scripts/elf_loader_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-process-syscall:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_PROCESS_SYSCALL_SELFTEST
	@bash scripts/process_syscall_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-process-lifecycle:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_PROCESS_LIFECYCLE_SELFTEST
	@bash scripts/process_lifecycle_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-exec-args:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_EXEC_ARGS_SELFTEST
	@bash scripts/exec_args_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-process-fd:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_PROCESS_FD_SELFTEST
	@bash scripts/process_fd_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-e820-frame:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_E820_SELFTEST
	@bash scripts/e820_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-e820: test-e820-frame

test-ramdisk:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_RAMDISK_SELFTEST
	@bash scripts/ramdisk_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-vfs:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_VFS_SELFTEST
	@bash scripts/vfs_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-scheduler-safety:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_SCHEDULER_SAFETY_SELFTEST
	@bash scripts/scheduler_safety_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-vm:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_VM_SELFTEST
	@bash scripts/vm_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-ipc:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_IPC_SELFTEST
	@bash scripts/ipc_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-red-team:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_REDTEAM_SELFTEST
	@bash scripts/red_team_test.sh; status=$$?; $(MAKE) -B all; exit $$status

test-blue-team: test-red-team

test-static-analysis:
	@bash scripts/static_analysis_test.sh

test-qemu-preflight: all
	@bash scripts/qemu_runtime_preflight_test.sh

test-red-team-tooling: test-address-space
	@bash scripts/tooling_red_team_test.sh

test-meta-loop: test-red-team-tooling test-red-team
	@bash harness-engineering/.agent/skills/regression-validation/scripts/check_harness_contract.sh

# This test covers the in-kernel rescue shell, which reports on COM1.
test-shell-io:
	@$(MAKE) -B all KERNEL_DEFINES=-DENABLE_RESCUE_SHELL
	@bash scripts/shell_io_test.sh; status=$$?; $(MAKE) -B all; exit $$status

.PHONY: test-graphics
test-graphics: $(OS_IMG)
	@bash scripts/graphics_test.sh

test-userland: $(OS_IMG)
	@bash scripts/userland_test.sh

# Runs kernel/simplefs.c on the host, so it needs neither QEMU nor the image.
test-simplefs:
	@bash scripts/simplefs_test.sh

test-guest-disk: $(OS_IMG)
	@python3 -B scripts/upgrade_test.py
	@bash scripts/guest_disk_test.sh

clean: guard-paths
	rm -rf $(BUILD_DIR)

-include $(BUILD_DIR)/*.d $(USER_BUILD)/*.d

FORCE:

.PHONY: all guard-paths guest-disk upgrade-disk reset-disk run run-serial test test-deep test-link test-boot test-shell test-marker-surface test-syscall test-exception test-exception-div0 test-exception-gpf test-exception-pagefault test-scheduler test-paging test-memory test-usermode test-timer test-timer-preemption test-allocator test-address-space test-syscall-negative test-syscall-file test-elf-loader test-process-syscall test-process-lifecycle test-exec-args test-process-fd test-e820-frame test-e820 test-ramdisk test-vfs test-scheduler-safety test-vm test-ipc test-red-team test-blue-team test-static-analysis test-qemu-preflight test-red-team-tooling test-meta-loop test-shell-io test-userland test-simplefs test-guest-disk clean FORCE
