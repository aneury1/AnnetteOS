# AnnetteOS

AnnetteOS is a compact 32-bit i386 operating system written in C and assembly.
It boots from GRUB2 (Multiboot2) or QEMU's `-kernel` option (Multiboot1), and
ships with keyboard/mouse input, several graphics modes, a desktop GUI, an
RTL8139 network stack, a shell, and a userland SDK with its own flat binary
format and system calls.

```
  _   _   _  _  _ _____ _____ _____   ___  ___
 / \ | \ | || \| |_   _|_   _| ____| / _ \/ __|
/ _ \|  \| || .` | | |   | | |  _|  | | | \__ \
/_/ \_\_|\__||_|\_| |_|   |_| |_____|  \___/|___/
```

## Features

- **Boot**: Multiboot1 header (QEMU `-kernel`) and Multiboot2 header (GRUB2 ISO,
  FAT32 VM/USB disk, real hardware). Installs its own flat GDT, IDT, PIC remap,
  PIT timer at 100 Hz and a 32 KiB kernel stack.
- **Storage**: generic block layer with polled legacy ATA PIO (IDE), AHCI SATA
  and xHCI USB mass-storage drivers. A self-contained FAT12/FAT16/FAT32
  filesystem (read/write, VFAT long names, subdirectories, MBR/GPT discovery)
  mounts the first FAT volume found and persists changes back to the disk.
- **Video**:
  - GRUB framebuffer (1024x768x32 requested through the Multiboot2 header)
  - Bochs VBE / QEMU stdvga mode switching: 800x600, 1024x768, 1280x720,
    1280x800 at 32 bpp
  - 32/24/16 bpp framebuffer rendering and a VGA text 80x25 fallback
- **Input**: PS/2 keyboard (shift, caps lock, Ctrl+A..Z control codes, arrows,
  Home/End/PgUp/PgDn/Delete, F1..F4, ESC, backspace) and a PS/2 mouse.
- **GUI**: desktop with icons, taskbar, clock, draggable/focusable/closable
  windows, software cursor, Terminal, System Information, Network, Video,
  Browser, Paint, File Manager and three SDL games (Battle, Snake, Tetris),
  plus an editor that saves files to an in-memory filesystem (ramfs) or back
  to FAT. The File Manager browses the
  mounted FAT disk, creates/renames/deletes files and folders, and opens files
  in the editor. Paint supports freehand brush, eraser, line, rectangle,
  16 colors, four brush sizes, and saving/loading the canvas in ramfs.
- **Shell**: works both in the GUI terminal and in the text console (VGA text
  or framebuffer console).
- **Networking**: polling RTL8139 driver with ARP, IPv4, ICMP ping, UDP, DHCP,
  DNS A-record resolution and a blocking client-side TCP implementation. QEMU
  user networking (`-nic user,model=rtl8139`) works out of the box (DHCP gives
  10.0.2.15, gateway 10.0.2.2, DNS 10.0.2.3).
- **Userland SDK**: freestanding i386 programs linked at `0x00800000`, packed
  into an embedded initrd, executed in ring 0 through `int 0x80` system calls.
  Includes `crt0`, a freestanding libc with headers for stdio/stdlib/string/
  ctype/unistd/fcntl/dirent/sys/stat/time/math/errno/assert (stdio streams,
  formatted I/O, malloc, qsort, file/directory access, network wrappers), an
  SDL2-compatible software graphics/event SDK (`<SDL2/SDL.h>`), and example
  programs (`hello`, `calc`, `sysinfo`, `keytest`, a `curl`-style HTTP client,
  a tiny text-mode web browser, and the SDL games Battle, Snake and Tetris).
- **In-OS C compiler**: bundled TinyCC 0.9.28rc runs as a userland program
  (`tcc`, also available as `cc`). It compiles C source from the initrd, ramfs
  or a FAT disk in memory and runs it immediately, or emits a standalone static
  ELF32 executable (`tcc -o prog.elf prog.c`) with entry `_start` at
  `0x00800000` that the shell can run with `run prog.elf` or `./prog.elf`.
  Built-in standard C headers, `annette.h`, libc/stdio/math/setjmp helpers,
  x87 floating point and 64-bit integer support are included; no separate
  build step or compiler install is needed.
- **Scripts**: build wrapper, hybrid BIOS/UEFI ISO builder, QEMU launcher, USB
  installer (`--fat` writes the bootable FAT32 storage image), bootable FAT32
  VM/USB disk image builder, FAT image tools, program scaffolder,
  cross-toolchain builder, and a CachyOS/Arch package setup script.

## Quick start (CachyOS / Arch Linux)

```bash
./setup_cachy.sh                 # installs gcc-multilib, grub, xorriso, qemu, ...
make -j"$(nproc)"                # builds kernel, userland and embedded initrd
./scripts/run_vm.sh              # boot in QEMU with the graphical desktop
./scripts/make_iso.sh            # create build/annetteos.iso (BIOS + UEFI)
./scripts/run_vm.sh --iso        # boot the ISO in QEMU
```

`setup_cachy.sh` options: `--cross` (also build the optional `i686-elf` cross
toolchain), `--kvm` (add your user to the `kvm` group), `-y` (non-interactive
pacman).

On other distributions install the equivalents of: `gcc` with 32-bit multilib
support, `binutils`, `nasm` (only needed if you want to rebuild assembly via
nasm; the build uses GNU `as`), `grub` tools (`grub-mkrescue`, `grub-mkimage`,
`grub-install`), `xorriso`, `mtools`, `dosfstools`, `parted`, `qemu-system-x86`,
`python3`. Or build the cross toolchain and skip multilib (see below).

## Repository layout

```
boot.s                     Multiboot1 + Multiboot2 headers, GDT, entry point
linker.ld                  Kernel linker script (loads at 1 MiB)
Makefile                   Kernel + userland + initrd build rules
setup_cachy.sh             Dependency installer for CachyOS/Arch
third_party/tinycc/        Bundled TinyCC 0.9.28rc (upstream sources, untouched)

kernel/
  kernel.c                 Kernel entry, init sequence, desktop/text main loops
  bootinfo.c               Multiboot1/2 info parsing, framebuffer, cmdline
  console.c                Serial (COM1) + VGA text + framebuffer console output
  syscall.c                int 0x80 system call dispatcher
  initrd.s                 .incbin of build/initrd.img
  arch/                    isr.s, idt.c, timer.c, power.c, program.s
  drivers/                 serial, vga, video, keyboard, mouse, pci, rtc, ata,
                           ahci, usbmsc, block (ATA/AHCI/USB block devices)
  fs/initrd.c              Initrd reader + ramfs + directory-aware VFS (FAT overlay)
  fs/fat.c                 FAT12/FAT16/FAT32 read/write filesystem + VFAT LFN
  gui/gui.c                Desktop, windows, apps, games, editor, Paint, Files, event loop
  gui/browser.c            GUI HTML/CSS browser (rendered in a window)
  lib/                     string.c, fmt.c, font8x8.c
  mm/heap.c                Simple free-list heap (up to 0x007F0000)
  net/                     rtl8139.c (NIC driver), net.c (ARP/IP/ICMP/UDP/DHCP/DNS),
                           tcp.c (blocking client-side TCP)
  shell/shell.c            Shell parser and commands

user/
  include/annette.h        Syscall wrappers and types; standard libc headers
  lib/crt0.s               Entry point: clears BSS, calls main(args), exits
  lib/libc.c               Freestanding libc (stdio, malloc, files, dirent, math)
  lib/tcc_crt0.s, tcc_crt.c Startup glue for standalone TinyCC-generated ELF
  user.ld                  User program linker script (base 0x00800000)
  include/annette_game.h   Shared 5x7 bitmap text/rectangle helpers for SDL games
  programs/                hello.c, calc.c, sysinfo.c, keytest.c, curl.c, browser.c,
                           battle.c, snake.c, tetris.c
  sdl/sdl.c                SDL2-compatible software rendering/window/event SDK
  tcc/                     In-OS TinyCC port: driver, freestanding libc/OS shims,
                           runtime symbol table, embedded virtual headers
  files/                   Data files packed into the initrd (README.txt, hello.c)

iso/boot/grub/grub.cfg     GRUB menu (graphics, text, safe modes)
scripts/                   build.sh, make_iso.sh, run_vm.sh, qemu_fat_vm.sh,
                           install_usb.sh, make_vm_disk.sh, make_fat_disk.sh,
                           export_fat.sh, new_program.sh
tools/                     mkinitrd.py, mk_tcc_headers.py (embedded C headers),
                           annette-cc standalone compiler driver,
                           i686-annette-* compiler wrappers
toolchain/build-toolchain.sh   Optional i686-elf binutils + GCC build
```

## Building

```bash
make -j"$(nproc)"          # default target: build/annette.elf (and initrd)
make user                  # only build user programs
make initrd                # rebuild build/initrd.img
make clean
./scripts/build.sh         # wrapper: make all
./scripts/build.sh --clean --iso   # clean build + build/annetteos.iso
```

Outputs:

- `build/annette.elf` - kernel with the initrd embedded
- `build/initrd.img` - initrd archive (13 files, ~859 KB, including `tcc.bin`, the SDL games and `annette_rt.o`)
- `build/user/*.bin` - flat userland binaries
- `build/user/annette_rt.o` - relocatable runtime linked into TinyCC ELF output
- `build/tcc/tcc.bin` - in-OS TinyCC compiler binary (~263 KB)
- `build/annetteos.iso` - bootable ISO (when the ISO target is used)

Useful Makefile variables:

| Variable | Meaning | Default |
|----------|---------|---------|
| `CROSS` | Toolchain prefix (`i686-elf-`, `i686-annette-`, or empty for host `gcc -m32`) | empty |
| `QEMU` | QEMU binary for `make run` / `run-text` | `qemu-system-i386` |
| `PYTHON` | Python interpreter | `python3` |

## Running in QEMU

```bash
./scripts/run_vm.sh                # kernel via -kernel, graphical display
./scripts/run_vm.sh --text         # force text console (passes "text")
./scripts/run_vm.sh --nogui        # framebuffer console, no desktop
./scripts/run_vm.sh --headless     # no window; serial console on stdout
./scripts/run_vm.sh --iso          # boot build/annetteos.iso like a CD-ROM
./scripts/run_vm.sh --image build/annetteos.img   # boot a raw disk image
./scripts/run_vm.sh --text --fat build/fat.img    # attach a FAT disk image
./scripts/run_vm.sh --fat build/fat.img --fat-export build/exported
./scripts/run_vm.sh --mem 256M

# One-step FAT VM: create build/annette_fat.img if missing, seed it with
# README.txt and /src/hello.c, boot QEMU with it attached, and export the
# resulting FAT contents to build/annette_fat.files on exit.
./scripts/qemu_fat_vm.sh --text
./scripts/qemu_fat_vm.sh --headless --export build/fat_export
./scripts/qemu_fat_vm.sh --create-only --force --type 32 --size 64
./scripts/qemu_fat_vm.sh --dir ./my_sources --force
```

`run_vm.sh` adds `-vga std -nic user,model=rtl8139 -no-reboot` and uses KVM
(`-enable-kvm -cpu host`) automatically when `/dev/kvm` is accessible. In
windowed mode the kernel log goes to `build/serial.log`; with `--headless`
it is printed on stdout (COM1 is also polled for input, so shell commands can
be piped or typed over the serial connection). If no
`DISPLAY`/`WAYLAND_DISPLAY` is set the script falls back to headless mode.

You can also use the Makefile directly: `make run` and `make run-text`.

### Kernel command line options

Passed via GRUB (`multiboot2 /boot/annette.elf text`) or `-append` with
`-kernel`:

- `text` - do not auto-start the GUI; if there is no bootloader framebuffer,
  skip Bochs VBE as well and stay in VGA text mode.
- `nogui` - start in the console instead of the desktop (the `gui` shell
  command can still start it later when graphics are available).

Default behaviour: use the GRUB framebuffer if present, otherwise try Bochs
VBE 1024x768x32, otherwise VGA text. The GUI starts automatically whenever a
linear framebuffer is active and neither `text` nor `nogui` was given.

## Shell and GUI

Shell commands (`help` lists them):

| Command | Description |
|---------|-------------|
| `help`, `about` | Command list / banner |
| `clear` | Clear console or terminal window |
| `echo <text>` | Print text |
| `ls [path]`, `cat <file>`, `rm <file>` | List/show/remove initrd, ramfs and FAT files |
| `pwd`, `cd [dir]` | Show/change the unified VFS working directory |
| `mkdir <dir>`, `rmdir <dir>` | Create/remove directories (ramfs, with FAT overlay) |
| `write <file> [text]`, `touch <file>` | Write/create files (FAT when mounted, else ramfs) |
| `mv <src> <dst>` | Rename/move a file or directory (ramfs or FAT) |
| `fat [info\|sync]` | Show FAT volume details or flush cached metadata |
| `run <prog> [args]` | Run a flat `.bin` or static ELF program (`run calc 12 + 30 * 2`) |
| `battle`, `snake`, `tetris` | Play the built-in SDL arcade games (same as `run battle`, etc.) |
| `tcc [opts] <file.c>`, `tcc -e '<C>'` | Compile and run C in memory; add `-o out.elf` to write an executable |
| `curl [options] <url>` | HTTP client example (`run curl` and `curl` are equivalent) |
| `browser [opts] [url]` | Tiny text web browser (`browser <url>` and `web` also work) |
| `edit [file]` | Open the GUI editor (Ctrl+S saves to ramfs) |
| `open <app>` | Open GUI app: `terminal`, `about`, `net`, `video`, `editor`, `browser`, `paint`, `files`, `battle`, `snake`, `tetris` |
| `gui`, `startx`, `desktop` | Start the desktop (switches to graphics if possible) |
| `video [list]`, `video set <WxH>` | Show/change graphics mode |
| `net` | Show network configuration |
| `net dhcp` / `net static <ip> <gw> <mask> <dns>` | Configure IPv4 |
| `net ping <ip\|host> [count]` | ICMP echo (resolves hostnames via DNS) |
| `net dns <name>`, `net arp <ip>` | DNS lookup / ARP query |
| `net send <ip> <port> <text>` | Send a UDP datagram |
| `sysinfo`, `mem`, `lspci` | System, heap and PCI information |
| `date`, `uptime` | RTC time / PIT uptime |
| `keys` | Keyboard test program (prints key codes until ESC) |
| `sleep <ms>` | Busy-sleep |
| `reboot`, `shutdown` | Power control |

### In-OS C compiler (TinyCC)

The bundled TinyCC 0.9.28rc port lives in `third_party/tinycc` and `user/tcc`.
It is linked into a single freestanding flat binary (`tcc.bin`, included in the
initrd). Without `-o`, it uses `libtcc`'s in-memory output mode: it parses,
compiles and relocates the source inside the ring-0 userland address space,
resolves `main`, runs it, and returns its exit code to the shell. With
`-o out.elf`, it links a static ELF32 executable against the embedded
`annette_rt.o` runtime (libc + syscall shims, entry `_start` at `0x00800000`)
and writes it through the VFS. Standard headers are compiled into `tcc.bin` as
virtual files and available without a toolchain installation:

```text
annette> tcc hello.c                 # sample source included in the initrd
annette> tcc hello.c one two         # program argv: hello.c one two
annette> cc hello.c                  # cc is a shell alias for tcc
annette> tcc -run hello.c            # -run is accepted for familiarity
annette> tcc -Iinc -DEXTRA=55 -include stdio.h prog.c
annette> tcc -e 'int main(void){ return 7; }'
annette> tcc -include stdio.h -e 'int main(void){ printf("hi\n"); return 0; }'
annette> tcc -o hello.elf hello.c      # emit standalone static ELF32
annette> run hello.elf one two         # or: ./hello.elf one two
```

Sources can come from the initrd (for example `hello.c` or `README.txt`),
ramfs (`write`/editor), or an attached FAT disk (`write`, File Manager/editor
saved files, or files copied from the host). The compiler reads the file
through `SYS_READFILE`, so FAT paths such as `/src/test.c` work from the shell
and relative header paths are resolved against `-I` directories and the
embedded headers. Programs receive `argc`/`argv` (the source file or `<eval>`
is `argv[0]`). Supported options include `-I`, `-D`, `-U`, `-include`,
`-isystem`, `-nostdinc`, `-w`, `-O*`, `-W*`, `-std=*`, `-f*`, `-m*`, `-g`,
`-v`, `-run`, and `-o <file.elf>` for standalone executable output. ELF output
is static and single-process; there is no dynamic linker or separate object/
library link step beyond the built-in runtime.

Headers embedded in `tcc.bin` cover the usual freestanding C surface:
`stddef.h`, `stdarg.h`, `stdbool.h`, `stdint.h`, `inttypes.h`, `limits.h`,
`stdio.h`, `stdlib.h`, `string.h`, `ctype.h`, `errno.h`, `assert.h`,
`setjmp.h`, `time.h`, `math.h`, `fcntl.h`, `unistd.h`, `dirent.h`,
`sys/stat.h`, `sys/time.h`, `sys/mman.h`, and the AnnetteOS `annette.h`
syscall API. Generated programs can
call the exported libc/stdio/string/malloc/qsort/printf/time/math/setjmp
helpers, the `annette.h` syscalls, and 64-bit integer helpers. Floating point
uses the x87 stack (no SSE/MMX is required); there is no paging, so generated
code runs executable straight from the heap and `mmap`/`mprotect` are memory
allocator/no-op shims rather than virtual-memory operations.

The shell `write` command is convenient for small single-line sources
(`write r.c 'int main(void){return 7;}'`) but is limited by the 256-byte shell
line; for larger programs use the GUI editor (ramfs/FAT), copy a source file
onto a FAT disk from the host, or attach a FAT image containing the file. The
built-in `hello.c` demonstrates `printf`, `malloc`, `snprintf` and program
arguments. Host-side build rules compile the TCC core and shims with x87
flags (`-mno-sse -mno-mmx`), generate `build/tcc/tccdefs_.h` with the host
`c2str` helper and `build/tcc/tcc_headers.c` with `tools/mk_tcc_headers.py`,
then link `build/tcc/tcc.elf` into `build/tcc/tcc.bin`.

### Built-in games

Three playable SDL games are built from `user/programs/*.c` and included in
the initrd. They use the same SDL2-compatible software SDK as any other
userland program, and can be launched from the desktop icons, from the GUI
terminal, or from the text console with `battle`, `snake`, `tetris`, or
`run <name>`.

- **Battle** (`battle.c`) - a Battle City-style tank game: defend the eagle
  from waves of enemy tanks on a 13x13 tile field. Bricks are destroyed by
  shots, steel blocks them, water blocks tanks, and the player has three
  lives across increasing stages. Controls: arrow keys or WASD move, Space
  fires, P pauses, R restarts, Esc/Q quits.
- **Snake** (`snake.c`) - eat apples to grow while avoiding the walls and
  your own tail; speed increases as the snake grows. Controls: arrows or WASD
  turn, P pauses, R restarts, Esc/Q quits; Enter or R restarts after game over.
- **Tetris** (`tetris.c`) - 10x20 falling-block puzzle with all seven
  tetrominoes, wall kicks, ghost piece, next-piece preview, scoring, levels
  and soft/hard drop. Controls: arrows or A/D move, Down/S soft drop, Up/W/X
  rotate clockwise, Z rotates counter-clockwise, Space hard drops, P pauses,
  R restarts, Esc/Q quits.

The SDL SDK (`user/include/SDL2/SDL.h`, `user/sdl/sdl.c`) provides a software
window surface, ARGB8888 drawing primitives and textures, and keyboard/mouse/
quit events. One SDL window is supported at a time; there is no audio. In
the desktop, a game runs in its own draggable window; on the text console it
uses a virtual window while still accepting PS/2 keyboard input. The games
also include `user/include/annette_game.h`, a tiny shared 5x7 bitmap font and
clipped rectangle helper.

GUI notes:

- Click desktop icons to open apps (Terminal, System, Network, Video, Editor,
  Browser, Paint, Files, Battle, Snake, Tetris). Drag windows by their title
  bar; click the red button or taskbar buttons to close/focus.
- **Files** (File Manager) lists the mounted FAT volume. Double-click or press
  Enter to enter a folder or open a file in the Editor; **N** creates a folder,
  **R** renames, **Delete** removes, **Backspace** goes up. The toolbar has
  Up, New Folder, Rename, Delete and Refresh. Files opened from Files are
  loaded from FAT and `Ctrl+S` writes them back to FAT.
- Shortcuts: **F1** System Information, **F2** Network, **F3** Video,
  **F4** Editor. In the shell/terminal, F1..F4 are forwarded to programs
  (for example `keytest` prints them); while on the desktop with no window
  focused they open the apps.
- In the editor `Ctrl+S` writes the current buffer to ramfs (or back to FAT
  when opened from the File Manager). In Paint, click a palette swatch and
  drag on the canvas to draw;
  use the Brush/Eraser/Line/Rect tools, cycle brush sizes, and click Save
  (or press `Ctrl+S`) to store the canvas as `paint.img` in ramfs. `b`, `e`,
  `l`, `r`, `[` and `]` also select tools/sizes while Paint is focused.

### Quick FAT VM

`scripts/qemu_fat_vm.sh` wraps `make_fat_disk.sh` and `run_vm.sh` into one
command. On first run it creates a FAT16 image at `build/annette_fat.img` and
seeds it with `README.txt` and a `/src/hello.c` source file; later runs reuse
that image so changes persist. Use `--force` to recreate it, `--dir DIR` to
seed from a host folder, `--empty` for an empty image, or `--create-only` to
prepare the image without booting. QEMU attaches it as an IDE disk and
AnnetteOS mounts it as the writable filesystem (the boot log shows
`fat: mounted FAT16 ...`). On exit the image is copied to
`build/annette_fat.files/` (or the folder passed with `--export`). Inside the
VM you can browse, write, create folders, and compile C directly on FAT:

```text
annette> ls
annette> cd src
annette> tcc -o hello.elf hello.c
annette> run hello.elf one two
annette> mkdir out
annette> write out/note.txt hello from fat
```

`--type 32 --size 64` creates a FAT32 image instead (FAT32 requires at least
about 33 MiB).

### FAT filesystem and persistent disk images

AnnetteOS includes a self-contained FAT12/FAT16/FAT32 filesystem on top of a
generic block layer backed by legacy ATA PIO (IDE), AHCI SATA and xHCI USB
mass-storage drivers. At boot it scans raw disks and MBR primary/extended/GPT
partitions on every detected block device and mounts the first FAT volume it
finds. Reads and writes go directly to the disk image, so files created or
changed in AnnetteOS persist across reboots and can be inspected with normal
host tools (`mdir`, `mcopy`, `fsck.fat`).

Features include VFAT long file names (create/read/rename/delete),
subdirectories, readable/writable 8.3 and LFN entries, FAT32 FSInfo updates,
cluster chain allocation/freeing, and read-only attribute enforcement.
Mounted FAT files are also visible through `fs_find`/`fs_read`,
`SYS_READFILE`, and `run` when no ramfs/initrd file shadows them.

Create a test image and boot with it:

```bash
./scripts/make_fat_disk.sh --type 32 --size 64 --label MYDISK build/fat.img
./scripts/run_vm.sh --text --fat build/fat.img
# inside AnnetteOS:
#   fat info
#   write hello.txt Hello from FAT
#   mkdir docs
#   mv hello.txt docs/hello.txt
#   cat docs/hello.txt
#   fat sync
mdir -i build/fat.img ::/docs
fsck.fat -n build/fat.img
```

The shell supports quoting for names with spaces, for example
`write "My Notes.txt" hello world`.

### File Manager and exporting the FAT image on exit

Start the desktop with a FAT disk attached:

```bash
./scripts/run_vm.sh --fat build/fat.img
# inside AnnetteOS: open files   (or click the Files desktop icon)
```

The File Manager can browse folders, create folders, rename/delete entries,
and open text files in the Editor where `Ctrl+S` saves them back to the FAT
image. Changes are flushed to the image immediately (`fat_sync` is called
after filesystem operations).

When QEMU exits (closing the window or running `shutdown` in AnnetteOS),
`scripts/run_vm.sh` automatically copies the FAT image's contents to a host
folder next to the image, e.g. `build/fat.files/`, preserving subdirectories
and long file names. Override the destination with `--fat-export DIR` or
`FAT_EXPORT_DIR`:

```bash
./scripts/run_vm.sh --fat build/fat.img --fat-export build/exported
# after the VM exits:
ls build/exported
```

The same copy can be run manually at any time:

```bash
./scripts/export_fat.sh build/fat.img build/exported
```

Export requires `mcopy` from `mtools`. `edit`/Paint saves still use ramfs on
purpose; their files are visible in `ls` alongside FAT entries, and files
opened through the File Manager editor save back to FAT.

## Bootable ISO, VM disk and real hardware

### ISO (`scripts/make_iso.sh` or `make iso`)

Creates `build/annetteos.iso` with GRUB and `iso/boot/grub/grub.cfg`. When
GRUB's `i386-pc` and `x86_64-efi` modules are installed (the default on Arch),
the image boots on both BIOS and UEFI machines and is a hybrid ISO that can be
written directly to a USB stick with `dd`. Menu entries: desktop GUI, text
console, safe VGA text and framebuffer console without GUI.

Environment overrides:

- `ISO_OUT=path` - output file (default `build/annetteos.iso`)
- `GRUB_DIR=path` - GRUB module directory if GRUB is installed in a
  non-standard prefix (can point to a platform dir with `modinfo.sh` or to a
  parent containing `i386-pc/`)
- `XORRISO=path` - xorriso binary
- `SKIP_BUILD=1` - do not rebuild the kernel first

### USB installer (`sudo ./scripts/install_usb.sh [--fat] /dev/sdX`)

Refuses partitions or mounted devices, shows `lsblk` information and asks for
confirmation (or `--yes`), then writes the selected image with `dd`.
**Everything on the target device is erased.**

- Default (ISO): builds `build/annetteos.iso` if needed and writes the hybrid
  BIOS/UEFI ISO. This boots the OS, but the stick itself is ISO9660; attach or
  install a FAT-formatted disk if you want persistent FAT storage.
- `--fat`: writes the bootable GPT/FAT32 image from `make_vm_disk.sh`
  (`build/annetteos.img`, built if needed; use `--image FILE` or pre-build it
  with `make_vm_disk.sh -s 512M` for a larger volume). The FAT32 ESP is both
  the boot partition and the writable FAT filesystem mounted by AnnetteOS, so
  shell files, File Manager folders and Editor saves persist on the same stick.

Real hardware notes:

- UEFI Secure Boot must be disabled (the GRUB included is unsigned).
- **Storage**: the kernel probes legacy IDE (ATA PIO), AHCI SATA and xHCI USB
  mass-storage controllers. The bootable GPT/FAT32 image works on all three:
  write it to a USB stick with `install_usb.sh --fat`, or to an internal
  SATA/IDE disk. On UEFI/BIOS setup set SATA to AHCI (or IDE/legacy) mode,
  not vendor RAID. USB sticks must be on an xHCI root port; USB hubs and
  EHCI/UHCI-only controllers are not supported. FAT volumes must use
  512-byte logical sectors. Disks are probed in order ATA, AHCI, then USB,
  and the first FAT volume found is mounted (so with a stick plus an internal
  FAT disk, the internal disk wins).
- A PS/2 keyboard and mouse are used directly; USB keyboards/mice work only
  if the firmware provides legacy USB (PS/2) emulation. Do not expect USB HID
  hotplug support.
- Graphics come from the GRUB framebuffer (VBE/GOP, 1024x768x32 requested) or
  Bochs VBE if present; otherwise the kernel falls back to VGA text.
- The only network driver is RTL8139 PCI. On most physical machines the
  on-board NIC is not an RTL8139, so networking works in QEMU or with an
  RTL8139 card.
- Kernel logs are written to COM1 (115200 8N1) on all boot paths.

### Bootable FAT32 disk image (`sudo ./scripts/make_vm_disk.sh`)

Creates a GPT raw disk image (`build/annetteos.img`, default 160 MiB) with a
2 MiB BIOS boot partition and a FAT32 EFI System Partition containing GRUB,
the kernel and `grub.cfg`. It uses `losetup`/`mount`, so it needs root and
re-executes itself through `sudo`; the resulting image is owned by the calling
user. Because the ESP is FAT32, AnnetteOS mounts it as its writable filesystem
both in QEMU and when the image is booted from a SATA/IDE disk or a USB stick.
Boot it in QEMU or write it to USB with:

```bash
./scripts/make_vm_disk.sh
./scripts/run_vm.sh --image build/annetteos.img
sudo ./scripts/install_usb.sh --fat --no-build --image build/annetteos.img /dev/sdX
```

Use `--no-efi` for a BIOS-only image, `-s 512M` to change the size or
`-o FILE` to change the output path. The FAT filesystem mounted in AnnetteOS
is the image's `ANNETTEOS` FAT32 partition; boot files live under `/boot`,
and user-created files appear at the root of that partition.

## Writing userland programs

Programs live in `user/programs/*.c`. Each is compiled freestanding and linked
with `user/user.ld` at `0x00800000`, then converted to a flat binary and packed
into `build/initrd.img` by `tools/mkinitrd.py`.

```bash
./scripts/new_program.sh myprog        # creates user/programs/myprog.c
make -j"$(nproc)"                       # builds build/user/myprog.bin + initrd
./scripts/run_vm.sh                     # inside AnnetteOS: run myprog hello
```

`new_program.sh --data` also creates `user/files/<name>.txt`, which appears as
`<name>.txt` in the initrd. File names are limited to 31 characters, names are
truncated/restricted to the 32-byte entry, and the initrd holds at most 64
files.

Program skeleton:

```c
#include "annette.h"

int main(const char *args) {
    printf("myprog: args=%s uptime=%u ms\n", args ? args : "", sys_uptime_ms());
    return 0;
}
```

`main` receives the argument string typed after the program name (e.g.
`run calc 12 + 30` passes `"12 + 30"`). The SDK (`user/include/annette.h`)
provides inline syscall wrappers and `strlen`, `strcmp`, `strncmp`, `strchr`,
`strstr`, `strcpy`, `strncpy`, `memcpy`, `memset`, `atoi`, `putchar`, `puts`,
`printf` (`%s %c %d %u %x %X %p %%`, width/zero-padding), `getchar`,
`readline` and `format_ip`. Native graphics programs can also use the
SDL2-compatible software SDK in `user/include/SDL2/SDL.h` and `user/sdl/sdl.c`
(windows, surfaces, primitives, textures and keyboard/mouse events); see
`battle.c`, `snake.c` and `tetris.c` for complete examples.

### Example: `curl` HTTP client

`user/programs/curl.c` is a small curl-like client built entirely on the
userland TCP/DNS syscalls. Inside AnnetteOS (networking enabled, e.g. QEMU's
default user network):

```text
annette> run curl http://example.com/
annette> curl -i http://10.0.2.2:8080/index.html
annette> curl -I http://example.com/
annette> curl -v -m 5 http://example.com/
```

Options: `-i` include response headers, `-I` send a HEAD request, `-s` quiet,
`-v` verbose connection diagnostics, `-m SECONDS` connect timeout, `--help`.
It supports plain `http://` only (no TLS/HTTPS) and writes the response body
to the console; `curl <args>` in the shell is shorthand for `run curl <args>`.

### Example: `browser` text browser

`user/programs/browser.c` is a lightweight terminal text browser built on the
same TCP/DNS syscalls and works in both the text console and the GUI terminal.
It fetches a page, strips HTML tags/scripts/styles, decodes common entities,
numbers links, and lets you follow them interactively:

```text
annette> run browser http://example.com/
annette> browser -d http://10.0.2.2:8080/index.html   # dump once and exit
annette> run browser --help
```

Options: `-d`/`--dump` render once and exit, `-m SECONDS` connection timeout
(1..120, default 5), `-h`/`--help`. Interactive commands: a link `<number>`,
`u <url>` (also `open`/`go`), `b`/`back`, `f`/`forward`, `r`/`reload`,
`l`/`links`, `h`/`help`, and `q`/`quit`. It supports relative URL resolution,
HTTP redirects, chunked responses, basic text formatting (`<p>`, headings,
lists, `<pre>`, `<br>`, `<hr>`, image `alt` text, tables with `|`) and a
bounded 32 KiB page / 48 link limit. Only plain `http://` is supported; HTTPS,
CSS, JavaScript, forms, images, IPv6 and non-HTTP schemes are not rendered
(links with unsupported schemes are reported when followed). In the shell,
`browser <args>` is shorthand for `run browser <args>` (and `web` is an alias).

### System calls

`int 0x80` with the syscall number in `eax` and arguments in
`ebx`, `ecx`, `edx`; the return value is placed in `eax`.

| # | Name | Arguments | Returns |
|---|------|-----------|---------|
| 1 | `SYS_EXIT` | `ebx` = exit code | does not return |
| 2 | `SYS_WRITE` | `ebx` = buffer, `ecx` = length | bytes written |
| 3 | `SYS_GETCHAR` | - | raw key code, or `-1` if none |
| 4 | `SYS_READLINE` | `ebx` = buffer, `ecx` = max length | length (line excludes newline) |
| 5 | `SYS_UPTIME` | - | milliseconds since boot |
| 6 | `SYS_READFILE` | `ebx` = name, `ecx` = buffer, `edx` = max | bytes read or negative error |
| 7 | `SYS_GETINFO` | `ebx` = `annette_sysinfo_t *` | 0 on success |
| 8 | `SYS_SLEEP` | `ebx` = milliseconds | 0 |
| 9 | `SYS_TICKS` | - | 100 Hz PIT ticks |
| 10 | `SYS_NET_DNS` | `ebx` = hostname, `ecx` = `uint32_t *ip` | 0 on success, negative error |
| 11 | `SYS_NET_CONNECT` | `ebx` = IP, `ecx` = port, `edx` = timeout ms | connection handle (>= 0) or negative error |
| 12 | `SYS_NET_SEND` | `ebx` = handle, `ecx` = buffer, `edx` = length | bytes sent or negative error |
| 13 | `SYS_NET_RECV` | `ebx` = handle, `ecx` = buffer, `edx` = max | bytes read (0 = EOF) or negative error |
| 14 | `SYS_NET_CLOSE` | `ebx` = handle | 0 on success |
| 15 | `SYS_GFX_OPEN` | `ebx` = `gfx_window_t *` | window handle or negative error |
| 16 | `SYS_GFX_CLOSE` | `ebx` = handle | 0 |
| 17 | `SYS_GFX_PRESENT` | `ebx` = handle, `ecx` = pixel buffer | 0 or negative error |
| 18 | `SYS_GFX_POLL` | `ebx` = handle, `ecx` = `gfx_event_t *` | events or negative error |
| 19 | `SYS_WRITEFILE` | `ebx` = path, `ecx` = data, `edx` = length | 0 on success, negative error |
| 20 | `SYS_MKDIR` | `ebx` = path | 0 on success, negative error |
| 21 | `SYS_RMDIR` | `ebx` = path | 0 on success, negative error |
| 22 | `SYS_UNLINK` | `ebx` = path | 0 on success, negative error |
| 23 | `SYS_READDIR` | `ebx` = path, `ecx` = `annette_dirent_t *`, `edx` = max | entry count or negative error |
| 24 | `SYS_STAT` | `ebx` = path, `ecx` = `annette_stat_t *` | 0 on success, negative error |
| 25 | `SYS_GETCWD` | `ebx` = buffer, `ecx` = size | 0 on success, negative error |

The network syscalls are blocking and poll the NIC while waiting, so they
also work from the GUI terminal (GUI events keep being pumped). IP addresses
use the same host-order integer format as `SYS_GETINFO` / `format_ip`.
Negative network errors are `-1` no NIC/IP, `-2` timeout, `-3` refused,
`-4` no free connection slot, `-5` closed, `-6` reset, `-7` invalid argument,
`-8` packet I/O failure (`NET_ERR_*` in `annette.h`).

`SYS_GETCHAR` returns printable characters, control codes (`\b`, `\n`, `\t`,
Ctrl+A..Z as 1..26) and special keys as `0x101 + n`: `KEY_UP` 0x101,
`KEY_DOWN` 0x102, `KEY_LEFT` 0x103, `KEY_RIGHT` 0x104, `KEY_F1`..`KEY_F4`
0x105..0x108, `KEY_HOME` 0x109, `KEY_END` 0x10A, `KEY_PGUP` 0x10B,
`KEY_PGDN` 0x10C, `KEY_DELETE` 0x10D. While a program runs in the GUI, the
kernel pumps GUI events during blocking waits (`SYS_GETCHAR`,
`SYS_READLINE`, `SYS_SLEEP`).

Userland limitations: there is no paging or user-mode isolation; programs run
in ring 0 with the kernel's flat segments, a single program runs at a time
synchronously, and binaries are loaded at `0x00800000` (flat `.bin` images are
copied there; static ELF32 programs have their `PT_LOAD` segments loaded at
their link addresses within the 16 MiB user window). There is no dynamic
linking.

## Cross-compilation and building binaries

The SDK/build system itself is the AnnetteOS binary toolchain: it compiles
freestanding i386 code, links against `crt0`/`libc` with `user/user.ld` at
`0x00800000`, and converts the ELF to a flat `.bin` packed into the initrd.
By default it uses the host `gcc -m32` toolchain. For a fully freestanding
cross toolchain:

```bash
./toolchain/build-toolchain.sh           # binutils 2.45 + gcc 15.1.0 -> toolchain/i686-elf
export PATH="$PWD/toolchain/i686-elf/bin:$PATH"
make CROSS=i686-elf- clean all
```

If the source tarballs are already present in `crosscompiler/`, the script
reuses them instead of downloading; environment overrides include
`BINUTILS_VERSION`, `GCC_VERSION`, `PREFIX`, `SRC_DIR`, `BUILD_DIR`, `JOBS`
and `--force`. Host requirements are installed by `setup_cachy.sh`
(`base-devel flex bison texinfo gmp mpfr libmpc curl xz`).

Alternatively the wrappers in `tools/` let you use `CROSS=i686-annette-`:
they use `toolchain/i686-elf/bin/i686-elf-*` if present, then `i686-elf-*`
from `PATH`, and finally fall back to host tools (`gcc -m32`, `as`, `ld`,
`objcopy`):

```bash
export PATH="$PWD/tools:$PATH"
make CROSS=i686-annette- clean all
```

To compile and link a standalone program binary directly (without adding it
to `user/programs/`), use `tools/annette-cc`:

```bash
tools/annette-cc -o /tmp/hello.bin user/programs/hello.c
CROSS=i686-annette- tools/annette-cc -o /tmp/curl.bin user/programs/curl.c
CROSS=i686-elf- tools/annette-cc -o /tmp/curl.bin user/programs/curl.c
```

`CROSS` is optional (default `i686-annette-`); `CROSS=` forces host tools.
To make a program appear inside the OS, put its `.c` file in
`user/programs/` (or run `scripts/new_program.sh <name>`) and run `make`;
the Makefile builds `build/user/<name>.bin` and repacks the initrd
automatically.

## Architecture and internals

### Memory map

| Region | Purpose |
|--------|---------|
| `0x00100000` | Kernel loaded (`_kernel_start`), `.boot`/`.text`/`.rodata`/`.data`/`.initrd`/`.bss` |
| `_kernel_end`..`0x007F0000` | Kernel heap (capped so user programs at `0x00800000` stay free) |
| `0x00800000` | Userland flat binaries / static ELF segments loaded here at run time |
| `0x0011E000`-ish stack | 32 KiB kernel stack (in `.bss`, top at `stack_top`) |
| `0x000B8000` | VGA text buffer fallback |
| VBE LFB / GRUB fb | Linear framebuffer (physical address from PCI BAR0 or boot info) |

### Boot flow

`boot.s` installs a flat GDT (selectors `0x08` code / `0x10` data), sets up the
stack and calls `kernel_main(magic, info)`. `bootinfo.c` parses both
Multiboot1 and Multiboot2 information (memory map, framebuffer tag, command
line, bootloader name). `video_init` picks GRUB framebuffer → Bochs VBE →
VGA text. Then `heap_init`, `interrupts_init` (IDT + PIC), `timer_init(100)`,
`keyboard_init`, `mouse_init`, and interrupts are enabled before initrd,
network and shell start. With graphics active and no `text`/`nogui` the main
loop enters `gui_run()`; otherwise it runs the text shell loop, polling the
network every 10 ms.

### Drivers and kernel services

- `serial.c`: COM1 output for the kernel log; `vga.c`: 80x25 text output;
  `video.c`: framebuffer primitives + Bochs VBE register interface; `console.c`
  routes kernel output to serial plus the active console (VGA text, framebuffer
  text console, or silent while the GUI owns the screen).
- `keyboard.c`: PS/2 IRQ1 scancode set 1 decoding with modifier state and a
  small ring buffer; `mouse.c`: PS/2 IRQ12 packet decoding.
- `heap.c`: first-fit free-list allocator with split/coalesce, capped at
  `0x007F0000`; ramfs entries for editor saves live in the initrd layer.
- `drivers/block.c`: generic sector-addressed block device registry.
  `drivers/ata.c`: polled ATA PIO LBA28 driver for IDE disks.
  `drivers/ahci.c`: polled AHCI SATA driver (command list/FIS/PRDT, LBA48
  read/write/flush) for PCI AHCI controllers.
  `drivers/usbmsc.c`: polled xHCI USB mass-storage driver (slot/endpoint
  setup, Bulk-Only Transport SCSI read/write/flush). `fs/fat.c`:
  FAT12/16/32 filesystem with VFAT LFN, MBR/extended/GPT partition discovery
  and persistent writes on all block devices.
- `net/rtl8139.c`: PCI discovery, bus-master DMA RX/TX rings, polling receive;
  `net/net.c`: Ethernet framing, ARP cache, IPv4 checksums, ICMP echo, UDP,
  DHCP client and DNS A-record resolver.
- `gui/gui.c`: single-threaded event loop; IRQs only enqueue events, the loop
  redraws the full desktop when dirty, handles windows and runs the shell
  inside the Terminal window.

### Initrd format

`tools/mkinitrd.py` writes a little-endian archive embedded with `.incbin`:
magic `"ANNI"`, a `u32` file count, then `count` entries of
`{ char name[32]; u32 size; u32 offset; }`, followed by file data. Names are
sorted; offsets point from the start of the image.

### Known limitations

- 32-bit protected mode, ring 0 only, no paging/virtual memory/TSS per process.
- Cooperative single-tasking: userland programs run to completion; no
  preemptive scheduler or multitasking.
- Network driver supports only RTL8139; the stack is IPv4-only with UDP and
  client-side TCP (no listening sockets, no TLS/HTTPS, no IPv6), and is
  polling based (no NIC interrupts). TCP currently keeps up to 4 connections,
  uses a simple stop-and-wait sender with retransmission, and has no
  out-of-order reassembly beyond duplicate trimming.
- GUI redraws the whole screen on changes (software rendering, 8x8 font) and
  uses a fixed set of windows/apps.
- Initrd is read-only at boot; ramfs provides writable files and directories
  (with a FAT overlay when a volume is mounted), and the standalone editor
  saves to ramfs while files opened from the FAT File Manager save back to the
  FAT volume.
- FAT support accepts only 512-byte logical sectors; it mounts the first FAT
  volume found (no multi-volume mount table), has no FAT defragmentation or
  formatting, and does not support exFAT or NTFS. Only the shell/filesystem
  layer exposes FAT paths (no per-process working directory).
- Storage drivers are polling-only: legacy ATA PIO uses LBA28 (up to 128 GiB
  per disk); AHCI SATA and xHCI USB mass storage use 32-bit sector addresses
  (up to ~2 TiB). The USB driver handles one bulk-only mass-storage device on
  an xHCI root port (no hubs, EHCI/UHCI, USB HID or hotplug).
- The in-OS TinyCC compiler runs code in memory or writes static single-file
  ELF32 executables (`-o`) linked against the built-in freestanding libc/
  AnnetteOS runtime. It does not produce separate object files, shared
  libraries, archives, or dynamic executables, and its libc is a subset rather
  than a full hosted C library. Compiled programs share the single ring-0
  address space and run synchronously to completion.

## Troubleshooting

- **`grub-mkrescue` fails with `modinfo.sh doesn't exist`**: GRUB modules were
  not found in `/usr/lib/grub/i386-pc`; install the `grub` package or point
  `GRUB_DIR` at your GRUB module directory (the `i386-pc` platform directory
  containing `modinfo.sh`).
- **QEMU window does not open / SSH session**: use `--headless`; serial output
  goes to stdout. In windowed mode see `build/serial.log`.
- **No network in a VM**: make sure the NIC is `rtl8139` (the run script and
  Makefile pass `-nic user,model=rtl8139`). In QEMU user networking DHCP
  should bind 10.0.2.15 automatically; `net` and `net ping 10.0.2.2` verify it.
  Without QEMU's built-in DNS at 10.0.2.3, `net dns` and hostnames in `curl`
  will fail (use a literal IP URL like `curl http://10.0.2.2:8080/`).
- **`curl`/`browser` says unsupported URL scheme**: only plain `http://` is
  implemented; HTTPS/TLS is not part of the network stack yet.
- **GUI looks wrong on real hardware**: choose "safe mode: VGA text only" in
  the GRUB menu (adds `text nogui`); if text looks fine but the desktop does
  not, the framebuffer address/format reported by firmware may be unusual.
- **`make` does not notice a removed program**: the initrd is regenerated on
  every build (and untouched when unchanged), so removing a file under
  `user/programs` or `user/files` is picked up automatically on the next
  `make`.
- **32-bit build fails**: install `gcc-multilib`/`lib32-gcc-libs` (CachyOS/Arch)
  or build the `i686-elf` cross toolchain and use `CROSS=i686-elf-`.

## Credits

- `kernel/lib/font8x8.c` contains the public-domain `font8x8_basic` 8x8 font.
- GRUB2, xorriso, QEMU and the GNU toolchain are external dependencies.
- `third_party/tinycc` contains TinyCC 0.9.28rc and retains its upstream
  license; the in-OS driver/shim files live in `user/tcc`.
