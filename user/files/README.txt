Welcome to AnnetteOS 1.0!
=========================

AnnetteOS is a small 32-bit i386 operating system written in C and assembly.
It boots from GRUB (Multiboot2) or QEMU's -kernel option (Multiboot1), and
includes:
  - PS/2 keyboard + mouse drivers (shift, caps lock, arrows, Ctrl combos)
  - Framebuffer drawing with GRUB framebuffer, Bochs VBE mode switching
    (800x600, 1024x768, 1280x720, 1280x800) and VGA text fallback
  - A desktop GUI with draggable windows, terminal, system info, network,
    video settings, text editor, HTTP browser, a drawing/Paint app, a FAT
    File Manager and three SDL games (Battle, Snake, Tetris)
  - A polling RTL8139 network stack: ARP, IPv4, ICMP ping, UDP, DHCP, DNS
    and a blocking TCP client
  - A userland SDK: flat i386 binaries loaded at 0x00800000 and run in ring 0
    through int 0x80 system calls (hello, calc, sysinfo, keytest, curl, browser)
    with an SDL2-compatible software graphics/event API
  - An in-OS TinyCC compiler (tcc/cc): compile and run C from the shell in
    memory or emit standalone ELF executables (-o prog.elf), with embedded
    standard headers, libc and the AnnetteOS annette.h API
  - A persistent FAT12/FAT16/FAT32 filesystem on IDE, AHCI SATA and xHCI USB
    disks (raw, MBR and GPT partitions, VFAT long file names,
    read/write/mkdir/rename/remove)

Shell highlights
----------------
  ls [path]              list initrd, ramfs and FAT files/directories
  cat README.txt         show a file
  fat info               show mounted FAT volume details
  write note.txt hello   create/overwrite a file (FAT if mounted, else ramfs)
  cd docs / pwd          change/show the unified VFS working directory
  mkdir docs / rmdir docs  create/remove directories (ramfs or FAT)
  mv a.txt b.txt         rename/move a file or directory
  rm a.txt / touch x     delete a file / create an empty file
  run hello              run userland program hello.bin
  run sysinfo            show system info via SYS_GETINFO
  run calc 12 + 30 * 2   calculate an expression
  run calc               interactive calculator (readline)
  battle                 play Battle City-style tank game (arrows/WASD,
                         Space fire, P pause, R restart, Esc quit)
  snake                  play Snake (arrows/WASD turn, P pause, R restart)
  tetris                 play Tetris (arrows move, Up/X/Z rotate, Space drop)
                         same as run battle / run snake / run tetris
  tcc hello.c [args]     compile and run hello.c from the initrd (cc alias)
  tcc -e 'int main(void){return 7;}'
                         compile and run an inline C source string
  tcc -include stdio.h -e 'int main(){printf("hi\n");return 0;}'
  tcc -Iinc -DNAME=1 file.c
                         compile a C file from ramfs/FAT with options
  write r.c 'int main(void){return 5;}'
                         write a small source (shell line max 256 bytes)
  tcc r.c                compile and run ramfs/FAT source, print exit code
  tcc -o r.elf r.c       write a standalone static ELF executable
  run r.elf one two      execute it (or: ./r.elf one two)
  keys                   keyboard test program
  video list             list available video modes
  video set 1280x720     switch display mode
  net                    show network configuration
  net ping 10.0.2.2      ping the QEMU gateway
  net dns example.com    resolve a hostname through DNS
  run curl http://example.com/
                         fetch a plain HTTP URL (curl <url> also works)
  run browser http://example.com/
                         tiny interactive text browser (links: type number,
                         b/f/r/u/l/h/q; browser <url> also works)
  edit notes.txt         open the GUI editor (Ctrl+S saves to ramfs)
  open net               open the Network app in the GUI
  open paint             open the Paint drawing app (Ctrl+S saves paint.img)
  open files             open the FAT File Manager (browse, new folder,
                         rename, delete, open files in the editor)
  open battle/snake/tetris
                         or click the Battle, Snake, Tetris desktop icons

Real hardware
-------------
Write the bootable FAT32 disk image to a USB stick (or SATA disk):
  ./scripts/make_vm_disk.sh
  sudo ./scripts/install_usb.sh --fat /dev/sdX
The image boots on BIOS and UEFI machines and its FAT32 partition is mounted
automatically as the writable filesystem. AnnetteOS accesses IDE disks, AHCI
SATA disks and xHCI USB sticks; use SATA AHCI (or IDE) mode, not vendor RAID.
USB keyboards/mice need firmware legacy USB (PS/2) emulation.

Try editing and saving a file from the desktop Editor, then `ls` and
`cat notes.txt` from a Terminal window to see ramfs contents. If you boot
with a FAT disk image (`./scripts/run_vm.sh --fat disk.img`), files written
with `write`, `mkdir`, `mv`, etc. are stored on that image and survive a
reboot. When QEMU exits, `scripts/run_vm.sh` also copies the FAT image's
files into a host folder next to the image (default `<image>.files/`, or
`--fat-export DIR`). Changes made from the File Manager and its editor are
written back to the FAT image and appear in that exported folder. Paint can draw
with brush, eraser, line and rectangle tools, 16 colors and four brush sizes;
Save/Load store the canvas in ramfs as paint.img.
