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
HOSTCC  ?= gcc

BUILD   := build
KERNEL  := $(BUILD)/annette.elf

COMMON_FLAGS := -m32 -ffreestanding -O2 -Wall -Wextra \
                -fno-stack-protector -fno-pie -fno-pic -fno-builtin \
                -mno-sse -mno-mmx -msoft-float -fno-asynchronous-unwind-tables \
                -fno-omit-frame-pointer
KCFLAGS := $(COMMON_FLAGS) -Ikernel/include
UCFLAGS := $(filter-out -msoft-float,$(COMMON_FLAGS)) -Iuser/include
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

# ---------------- in-OS TinyCC compiler ----------------
# Bundled TinyCC 0.9.28rc built freestanding, with AnnetteOS syscall/libc shims
# and embedded virtual headers.  It compiles/runs C in memory (TCC_OUTPUT_MEMORY).
TCC_BUILD      := $(BUILD)/tcc
TCC_BIN        := $(TCC_BUILD)/tcc.bin
TCC_EXE        := $(TCC_BUILD)/tcc.elf
TCC_CORE_SRCS  := libtcc.c tccpp.c tccgen.c tccdbg.c tccelf.c tccasm.c \
                  tccrun.c i386-gen.c i386-link.c i386-asm.c
TCC_CORE_OBJS  := $(patsubst %.c,$(TCC_BUILD)/%.o,$(TCC_CORE_SRCS))
TCC_APP_SRCS   := main.c tcc_libc.c tcc_syms.c tcc_register.c
TCC_APP_OBJS   := $(patsubst %.c,$(TCC_BUILD)/%.o,$(TCC_APP_SRCS))
TCC_CFLAGS     := -m32 -ffreestanding -Os -fno-stack-protector -fno-pie -fno-pic \
                  -fno-builtin -mno-sse -mno-mmx -fno-asynchronous-unwind-tables \
                  -fno-omit-frame-pointer -ffunction-sections -fdata-sections
TCC_INCS       := -Iuser/tcc/include -Iuser/tcc/prog_include -Iuser/tcc \
                  -I$(TCC_BUILD) -Ithird_party/tinycc -Iuser/include
TCC_PROG_HEADERS := $(wildcard user/tcc/prog_include/*.h \
                               user/tcc/prog_include/sys/*.h \
                               user/include/SDL.h user/include/SDL2/*.h)

USER_BINS += $(TCC_BIN)
TCC_RT_OBJ := $(BUILD)/user/annette_rt.o
INITRD_ARG := $(foreach f,$(DATA_FILES),$(notdir $(f))=$(f)) \
              $(foreach n,$(PROG_NAMES),$(n).bin=$(BUILD)/user/$(n).bin) \
              tcc.bin=$(TCC_BIN) annette_rt.o=$(TCC_RT_OBJ)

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

$(BUILD)/user/sdl.o: user/sdl/sdl.c user/include/annette.h user/include/SDL2/SDL.h
	@mkdir -p $(dir $@)
	$(CC) $(UCFLAGS) -c $< -o $@

$(BUILD)/user/%.o: user/programs/%.c user/include/annette.h
	@mkdir -p $(dir $@)
	$(CC) $(UCFLAGS) -c $< -o $@

$(BUILD)/user/%.elf: $(BUILD)/user/%.o $(BUILD)/user/crt0.o $(BUILD)/user/libc.o \
                     $(BUILD)/user/sdl.o user/user.ld
	$(LD) -m elf_i386 -T user/user.ld -nostdlib -z noexecstack \
	    $(BUILD)/user/crt0.o $< $(BUILD)/user/sdl.o $(BUILD)/user/libc.o $(LIBGCC) -o $@

$(BUILD)/user/%.bin: $(BUILD)/user/%.elf
	$(OBJCOPY) -O binary $< $@

# Freestanding runtime linked into ELF executables emitted by in-OS TinyCC.
$(BUILD)/user/tcc_crt0.o: user/lib/tcc_crt0.s
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) $< -o $@

$(BUILD)/user/tcc_crt.o: user/lib/tcc_crt.c
	@mkdir -p $(dir $@)
	$(CC) $(UCFLAGS) -c $< -o $@

$(TCC_RT_OBJ): $(BUILD)/user/tcc_crt0.o $(BUILD)/user/tcc_crt.o \
               $(BUILD)/user/libc.o $(TCC_BUILD)/tcc_syms.o $(TCC_BUILD)/libtcc1.o
	@mkdir -p $(dir $@)
	$(LD) -m elf_i386 -r $^ $(LIBGCC) -o $@

# ---------------- TinyCC build rules ----------------
$(TCC_BUILD)/c2str: third_party/tinycc/conftest.c
	@mkdir -p $(dir $@)
	$(HOSTCC) $< -DC2STR -o $@

$(TCC_BUILD)/tccdefs_.h: $(TCC_BUILD)/c2str third_party/tinycc/include/tccdefs.h
	$(TCC_BUILD)/c2str third_party/tinycc/include/tccdefs.h $@

$(TCC_BUILD)/tcc_headers.c: tools/mk_tcc_headers.py $(TCC_PROG_HEADERS) user/tcc/builtin_headers.h
	@mkdir -p $(dir $@)
	$(PYTHON) tools/mk_tcc_headers.py $@ user/tcc/prog_include user/include

$(TCC_BUILD)/tcc_headers.o: $(TCC_BUILD)/tcc_headers.c user/tcc/builtin_headers.h
	@mkdir -p $(dir $@)
	$(CC) $(TCC_CFLAGS) $(TCC_INCS) -c $< -o $@

$(TCC_BUILD)/%.o: third_party/tinycc/%.c $(TCC_BUILD)/tccdefs_.h user/tcc/config.h
	@mkdir -p $(dir $@)
	$(CC) $(TCC_CFLAGS) $(TCC_INCS) -DONE_SOURCE=0 -c $< -o $@

$(TCC_BUILD)/libtcc1.o: third_party/tinycc/lib/libtcc1.c
	@mkdir -p $(dir $@)
	$(CC) $(TCC_CFLAGS) -c $< -o $@

$(TCC_BUILD)/%.o: user/tcc/%.c $(TCC_BUILD)/tcc_headers.c
	@mkdir -p $(dir $@)
	$(CC) $(TCC_CFLAGS) $(TCC_INCS) -c $< -o $@

$(TCC_BUILD)/sdl.o: user/sdl/sdl.c user/tcc/prog_include/annette.h user/include/SDL2/SDL.h
	@mkdir -p $(dir $@)
	$(CC) $(TCC_CFLAGS) $(TCC_INCS) -c $< -o $@

$(TCC_BUILD)/tcc_setjmp.o: user/tcc/tcc_setjmp.S
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) $< -o $@

$(TCC_BUILD)/alloca.o: third_party/tinycc/lib/alloca.S
	@mkdir -p $(dir $@)
	$(CC) $(TCC_CFLAGS) -c $< -o $@

$(TCC_BUILD)/crt0.o: user/lib/crt0.s
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) $< -o $@

$(TCC_EXE): $(TCC_BUILD)/crt0.o $(TCC_APP_OBJS) $(TCC_BUILD)/tcc_headers.o \
            $(TCC_CORE_OBJS) $(TCC_BUILD)/libtcc1.o $(TCC_BUILD)/tcc_setjmp.o \
            $(TCC_BUILD)/alloca.o $(TCC_BUILD)/sdl.o user/user.ld
	@mkdir -p $(dir $@)
	$(LD) -m elf_i386 -T user/user.ld -nostdlib -z noexecstack --gc-sections \
	    $(TCC_BUILD)/crt0.o $(TCC_APP_OBJS) $(TCC_BUILD)/tcc_headers.o \
	    $(TCC_CORE_OBJS) $(TCC_BUILD)/libtcc1.o $(TCC_BUILD)/tcc_setjmp.o \
	    $(TCC_BUILD)/alloca.o $(TCC_BUILD)/sdl.o $(LIBGCC) -o $@

$(TCC_BIN): $(TCC_EXE)
	$(OBJCOPY) -O binary $< $@

# ---------------- initrd ----------------
# FORCE makes sure removed programs/data files disappear from the archive;
# mkinitrd.py does not touch the output when the bytes are unchanged.
.PHONY: FORCE
FORCE:

$(BUILD)/initrd.img: FORCE $(USER_BINS) $(TCC_RT_OBJ) $(DATA_FILES) tools/mkinitrd.py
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
