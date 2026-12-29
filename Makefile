# AnnetteOS build system
#
# Defaults to the host gcc/binutils with -m32 (multilib). To use a dedicated
# cross toolchain, pass CROSS=i686-elf- (see toolchain/build-toolchain.sh) or
# CROSS=i686-annette- (wrapper created by that script).

CROSS ?=
CC      := $(CROSS)gcc
AS      := $(CROSS)as
LD      := $(CROSS)ld
OBJCOPY := $(CROSS)objcopy
PYTHON  ?= python3
QEMU    ?= qemu-system-i386

BUILD   := build
KERNEL  := $(BUILD)/annette.elf

COMMON_FLAGS := -m32 -ffreestanding -O2 -Wall -Wextra \
                -fno-stack-protector -fno-pie -fno-pic -fno-builtin \
                -mno-sse -mno-mmx -msoft-float -fno-asynchronous-unwind-tables \
                -fno-omit-frame-pointer
KCFLAGS := $(COMMON_FLAGS) -Ikernel/include
UCFLAGS := $(COMMON_FLAGS) -Iuser/include
ASFLAGS := --32

LIBGCC := $(shell $(CC) $(COMMON_FLAGS) -print-libgcc-file-name)

# ---------------- kernel sources ----------------
KERNEL_ASM_SRCS := boot.s $(wildcard kernel/*.s kernel/*/*.s)
KERNEL_C_SRCS   := $(wildcard kernel/*.c kernel/*/*.c)
KERNEL_OBJS     := $(patsubst %.s,$(BUILD)/obj/%.o,$(KERNEL_ASM_SRCS)) \
                   $(patsubst %.c,$(BUILD)/obj/%.o,$(KERNEL_C_SRCS))

# ---------------- userland ----------------
PROG_SRCS  := $(wildcard user/programs/*.c)
PROG_NAMES := $(notdir $(basename $(PROG_SRCS)))
USER_BINS  := $(patsubst %,$(BUILD)/user/%.bin,$(PROG_NAMES))
DATA_FILES := $(wildcard user/files/*)
INITRD_ARG := $(foreach f,$(DATA_FILES),$(notdir $(f))=$(f)) \
              $(foreach n,$(PROG_NAMES),$(n).bin=$(BUILD)/user/$(n).bin)

.PHONY: all kernel user initrd run run-text iso clean help

all: $(KERNEL)

kernel: $(KERNEL)
user: $(USER_BINS)
initrd: $(BUILD)/initrd.img

# ---------------- generic compile rules ----------------
$(BUILD)/obj/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(KCFLAGS) -c $< -o $@

$(BUILD)/obj/%.o: %.s
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) $< -o $@

# initrd.s embeds build/initrd.img with .incbin
$(BUILD)/obj/kernel/initrd.o: kernel/initrd.s $(BUILD)/initrd.img
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) $< -o $@

$(BUILD)/user/crt0.o: user/lib/crt0.s
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) $< -o $@

$(BUILD)/user/libc.o: user/lib/libc.c user/include/annette.h
	@mkdir -p $(dir $@)
	$(CC) $(UCFLAGS) -c $< -o $@

$(BUILD)/user/%.o: user/programs/%.c user/include/annette.h
	@mkdir -p $(dir $@)
	$(CC) $(UCFLAGS) -c $< -o $@

$(BUILD)/user/%.elf: $(BUILD)/user/%.o $(BUILD)/user/crt0.o $(BUILD)/user/libc.o user/user.ld
	$(LD) -m elf_i386 -T user/user.ld -nostdlib -z noexecstack \
	    $(BUILD)/user/crt0.o $< $(BUILD)/user/libc.o $(LIBGCC) -o $@

$(BUILD)/user/%.bin: $(BUILD)/user/%.elf
	$(OBJCOPY) -O binary $< $@

# ---------------- initrd ----------------
# FORCE makes sure removed programs/data files disappear from the archive;
# mkinitrd.py does not touch the output when the bytes are unchanged.
.PHONY: FORCE
FORCE:

$(BUILD)/initrd.img: FORCE $(USER_BINS) $(DATA_FILES) tools/mkinitrd.py
	@mkdir -p $(BUILD)
	$(PYTHON) tools/mkinitrd.py $@ $(INITRD_ARG)

# ---------------- kernel image ----------------
$(KERNEL): $(KERNEL_OBJS) linker.ld
	@mkdir -p $(dir $@)
	$(LD) -m elf_i386 -T linker.ld -nostdlib -z noexecstack $(KERNEL_OBJS) $(LIBGCC) -o $@
	@echo "Built $@ ($$(stat -c%s $@) bytes)"

# ---------------- convenience targets ----------------
QEMU_GRAPHICS ?= -vga std
run: $(KERNEL)
	$(QEMU) -kernel $(KERNEL) -m 128M $(QEMU_GRAPHICS) \
	    -nic user,model=rtl8139 -serial stdio -no-reboot

run-text: $(KERNEL)
	$(QEMU) -kernel $(KERNEL) -m 128M -vga std -append "text" \
	    -nic user,model=rtl8139 -serial stdio -display none -no-reboot

iso: $(KERNEL)
	./scripts/make_iso.sh

clean:
	rm -rf $(BUILD)

help:
	@echo "Targets: all kernel user initrd run run-text iso clean"
	@echo "Variables: CROSS=i686-elf- QEMU=qemu-system-i386 PYTHON=python3"
	@echo "Standalone binary: tools/annette-cc [-o out.bin] source.c"
