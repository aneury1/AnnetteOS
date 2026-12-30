Welcome to AnnetteOS 1.0!
=========================

AnnetteOS is a small 32-bit i386 operating system written in C and assembly.
It boots from GRUB (Multiboot2) or QEMU's -kernel option (Multiboot1), and
includes:
  - PS/2 keyboard + mouse drivers (shift, caps lock, arrows, Ctrl combos)
  - Framebuffer drawing with GRUB framebuffer, Bochs VBE mode switching
    (800x600, 1024x768, 1280x720, 1280x800) and VGA text fallback
  - A desktop GUI with draggable windows, terminal, system info, network,
    video settings, text editor, HTTP browser and a drawing/Paint app
  - A polling RTL8139 network stack: ARP, IPv4, ICMP ping, UDP, DHCP, DNS
    and a blocking TCP client
  - A userland SDK: flat i386 binaries loaded at 0x00800000 and run in ring 0
    through int 0x80 system calls (hello, calc, sysinfo, keytest, curl, browser)

Shell highlights
----------------
  ls                     list initrd + ramfs files
  cat README.txt         show a file
  run hello              run userland program hello.bin
  run sysinfo            show system info via SYS_GETINFO
  run calc 12 + 30 * 2   calculate an expression
  run calc               interactive calculator (readline)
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

Try editing and saving a file from the desktop Editor, then `ls` and
`cat notes.txt` from a Terminal window to see ramfs contents. Paint can draw
with brush, eraser, line and rectangle tools, 16 colors and four brush sizes;
Save/Load store the canvas in ramfs as paint.img.
