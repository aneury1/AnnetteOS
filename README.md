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
  VM disk, real hardware). Installs its own flat GDT, IDT, PIC remap, PIT timer
  at 100 Hz and a 32 KiB kernel stack.
- **Video**:
  - GRUB framebuffer (1024x768x32 requested through the Multiboot2 header)
  - Bochs VBE / QEMU stdvga mode switching: 800x600, 1024x768, 1280x720,
    1280x800 at 32 bpp
  - 32/24/16 bpp framebuffer rendering and a VGA text 80x25 fallback
- **Input**: PS/2 keyboard (shift, caps lock, Ctrl+A..Z control codes, arrows,
  Home/End/PgUp/PgDn/Delete, F1..F4, ESC, backspace) and a PS/2 mouse.
- **GUI**: desktop with icons, taskbar, clock, draggable/focusable/closable
  windows, software cursor, Terminal, System Information, Network, Video,
  Browser and Paint apps, plus an editor that saves files to an in-memory
  filesystem (ramfs). Paint supports freehand brush, eraser, line, rectangle,
  16 colors, four brush sizes, and saving/loading the canvas in ramfs.
- **Shell**: works both in the GUI terminal and in the text console (VGA text
  or framebuffer console).
- **Networking**: polling RTL8139 driver with ARP, IPv4, ICMP ping, UDP, DHCP,
  DNS A-record resolution and a blocking client-side TCP implementation. QEMU
  user networking (`-nic user,model=rtl8139`) works out of the box (DHCP gives
  10.0.2.15, gateway 10.0.2.2, DNS 10.0.2.3).
- **Userland SDK**: freestanding i386 programs linked at `0x00800000`, packed
  into an embedded initrd, executed in ring 0 through `int 0x80` system calls.
  Includes `crt0`, a small libc (`printf`, `readline`, string/memory helpers,
  network wrappers), and example programs (`hello`, `calc`, `sysinfo`,
  `keytest`, a `curl`-style HTTP client, and a tiny text-mode web browser).
- **Scripts**: build wrapper, hybrid BIOS/UEFI ISO builder, QEMU launcher, USB
  installer, VM disk image builder, program scaffolder, cross-toolchain
  builder, and a CachyOS/Arch package setup script.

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

kernel/
  kernel.c                 Kernel entry, init sequence, desktop/text main loops
  bootinfo.c               Multiboot1/2 info parsing, framebuffer, cmdline
  console.c                Serial (COM1) + VGA text + framebuffer console output
  syscall.c                int 0x80 system call dispatcher
  initrd.s                 .incbin of build/initrd.img
  arch/                    isr.s, idt.c, timer.c, power.c, program.s
  drivers/                 serial, vga, video, keyboard, mouse, pci, rtc
  fs/initrd.c              Initrd reader + ramfs (used by the editor)
  gui/gui.c                Desktop, windows, apps, editor, event loop
  lib/                     string.c, fmt.c, font8x8.c
  mm/heap.c                Simple free-list heap (up to 0x007F0000)
  net/                     rtl8139.c (NIC driver), net.c (ARP/IP/ICMP/UDP/DHCP/DNS),
                           tcp.c (blocking client-side TCP)
  shell/shell.c            Shell parser and commands

user/
  include/annette.h        Syscall wrappers, types, libc prototypes
  lib/crt0.s               Entry point: clears BSS, calls main(args), exits
  lib/libc.c               Freestanding libc subset
  user.ld                  User program linker script (base 0x00800000)
  programs/                hello.c, calc.c, sysinfo.c, keytest.c, curl.c, browser.c
  files/                   Data files packed into the initrd (README.txt)

iso/boot/grub/grub.cfg     GRUB menu (graphics, text, safe modes)
scripts/                   build.sh, make_iso.sh, run_vm.sh, install_usb.sh,
                           make_vm_disk.sh, new_program.sh
tools/                     mkinitrd.py, annette-cc standalone compiler driver,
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
- `build/initrd.img` - initrd archive (7 files, ~53 KB by default)
- `build/user/*.bin` - flat userland binaries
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
./scripts/run_vm.sh --mem 256M
```

`run_vm.sh` adds `-vga std -nic user,model=rtl8139 -no-reboot` and uses KVM
(`-enable-kvm -cpu host`) automatically when `/dev/kvm` is accessible. In
windowed mode the kernel log goes to `build/serial.log`; with `--headless`
it is printed on stdout. If no `DISPLAY`/`WAYLAND_DISPLAY` is set the script
falls back to headless mode.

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
| `ls`, `cat <file>`, `rm <file>` | List, show, remove initrd/ramfs files |
| `run <prog> [args]` | Run a userland program (`run calc 12 + 30 * 2`) |
| `curl [options] <url>` | HTTP client example (`run curl` and `curl` are equivalent) |
| `browser [opts] [url]` | Tiny text web browser (`browser <url>` and `web` also work) |
| `edit [file]` | Open the GUI editor (Ctrl+S saves to ramfs) |
| `open <app>` | Open GUI app: `terminal`, `about`, `net`, `video`, `editor`, `browser`, `paint` |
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

GUI notes:

- Click desktop icons to open apps (Terminal, System, Network, Video, Editor,
  Browser, Paint). Drag windows by their title bar; click the red button or
  taskbar buttons to close/focus.
- Shortcuts: **F1** System Information, **F2** Network, **F3** Video,
  **F4** Editor. In the shell/terminal, F1..F4 are forwarded to programs
  (for example `keytest` prints them); while on the desktop with no window
  focused they open the apps.
- In the editor `Ctrl+S` writes the current buffer to ramfs (visible in `ls`
  and `cat`). In Paint, click a palette swatch and drag on the canvas to draw;
  use the Brush/Eraser/Line/Rect tools, cycle brush sizes, and click Save
  (or press `Ctrl+S`) to store the canvas as `paint.img` in ramfs. `b`, `e`,
  `l`, `r`, `[` and `]` also select tools/sizes while Paint is focused.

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

### USB installer (`sudo ./scripts/install_usb.sh /dev/sdX`)

Builds the ISO if needed, refuses partitions or mounted devices, shows
`lsblk` information and asks for confirmation (or `--yes`), then writes the
hybrid ISO with `dd`. **Everything on the target device is erased.**

Real hardware notes:

- UEFI Secure Boot must be disabled (the GRUB included is unsigned).
- A PS/2 keyboard and mouse are used directly; USB keyboards work only if the
  firmware provides legacy USB (PS/2) emulation. Do not expect USB HID hotplug
  support.
- Graphics come from the GRUB framebuffer (VBE/GOP, 1024x768x32 requested) or
  Bochs VBE if present; otherwise the kernel falls back to VGA text.
- The only network driver is RTL8139 PCI. On most physical machines the
  on-board NIC is not an RTL8139, so networking works in QEMU or with an
  RTL8139 card.
- Kernel logs are written to COM1 (115200 8N1) on all boot paths.

### Bootable VM disk image (`sudo ./scripts/make_vm_disk.sh`)

Creates a GPT raw disk image (`build/annetteos.img`, default 160 MiB) with a
2 MiB BIOS boot partition and a FAT32 EFI System Partition containing GRUB,
the kernel and `grub.cfg`. It uses `losetup`/`mount`, so it needs root and
re-executes itself through `sudo`; the resulting image is owned by the calling
user. Boot it with:

```bash
./scripts/make_vm_disk.sh
./scripts/run_vm.sh --image build/annetteos.img
```

Use `--no-efi` for a BIOS-only image, `-s 256M` to change the size or
`-o FILE` to change the output path.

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
`readline` and `format_ip`.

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
synchronously, and binaries must fit below `0x007F0000` (the heap ceiling)
and are loaded at `0x00800000` with no relocation or dynamic linking.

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
| `0x00800000` | Userland flat binaries loaded here at run time |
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
- Initrd is read-only at boot; the editor saves to a separate ramfs.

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
