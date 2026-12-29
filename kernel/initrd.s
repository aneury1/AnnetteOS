/* Embeds the userland archive built by tools/mkinitrd.py. */
.section .initrd, "a"
.incbin "build/initrd.img"
