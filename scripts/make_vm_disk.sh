#!/usr/bin/env bash
# Create a bootable raw disk image (GPT + BIOS boot partition + FAT32 EFI
# System Partition) with GRUB, the AnnetteOS kernel and grub.cfg.  The FAT32
# partition is also the writable FAT filesystem mounted by AnnetteOS, so the
# same image works in QEMU, on a SATA/AHCI disk or on a USB stick.
#
# Usage: scripts/make_vm_disk.sh [options]
#   -o, --output FILE   output image (default: build/annetteos.img)
#   -s, --size SIZE     image size for parted, e.g. 160M or 512M (default: 160M)
#       --no-efi        BIOS-only image (no EFI System Partition / x86_64-efi)
#   -h, --help          show this help
#
# The script needs root for losetup/mount; when run as a normal user it
# re-executes itself through sudo. The finished image is owned by that user.
# Boot in QEMU: scripts/run_vm.sh --image build/annetteos.img
# Write to USB: sudo scripts/install_usb.sh --fat /dev/sdX
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

OUT="${DISK_OUT:-$ROOT/build/annetteos.img}"
SIZE="${DISK_SIZE:-160M}"
NO_EFI=0
CROSS_PREFIX="${CROSS:-}"

usage() { sed -n '2,16p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; }
die() { printf 'make_vm_disk: %s\n' "$*" >&2; exit 1; }

while [[ $# -gt 0 ]]; do
    case "$1" in
        -o|--output)
            [[ $# -ge 2 ]] || { echo "make_vm_disk.sh: $1 needs a file" >&2; exit 2; }
            OUT="$2"; shift ;;
        -s|--size)
            [[ $# -ge 2 ]] || { echo "make_vm_disk.sh: $1 needs a size" >&2; exit 2; }
            SIZE="$2"; shift ;;
        --no-efi) NO_EFI=1 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "make_vm_disk.sh: unknown option '$1' (try --help)" >&2; exit 2 ;;
    esac
    shift
done

# Build the kernel as the invoking user first.
if [[ ! -f build/annette.elf || "${SKIP_BUILD:-0}" != "1" ]]; then
    make -j"$(nproc 2>/dev/null || echo 2)" ${CROSS_PREFIX:+CROSS="$CROSS_PREFIX"} all
fi
[[ -f build/annette.elf ]] || die "build/annette.elf not found"

mkdir -p "$(dirname "$OUT")"
OUT="$(cd "$(dirname "$OUT")" && pwd)/$(basename "$OUT")"

# Re-execute under sudo for loop device and mount operations.
if [[ "$EUID" -ne 0 ]]; then
    command -v sudo >/dev/null 2>&1 || die "root privileges are required for loop devices (sudo not found)"
    REARGS=(--output "$OUT" --size "$SIZE")
    [[ "$NO_EFI" == "1" ]] && REARGS+=(--no-efi)
    exec sudo -- "$0" "${REARGS[@]}"
fi

for t in parted losetup mount umount grub-install mkfs.vfat; do
    command -v "$t" >/dev/null 2>&1 || die "missing '$t' (install grub xorriso mtools dosfstools parted)"
done
[[ -f "$ROOT/iso/boot/grub/grub.cfg" ]] || die "iso/boot/grub/grub.cfg not found"

LOOP=""
MNT=""
cleanup() {
    set +e
    [[ -n "$MNT" && -d "$MNT" ]] && mountpoint -q "$MNT" && umount "$MNT"
    [[ -n "$MNT" ]] && rmdir "$MNT" 2>/dev/null
    [[ -n "$LOOP" ]] && losetup -d "$LOOP" 2>/dev/null
}
trap cleanup EXIT

rm -f "$OUT"
truncate -s "$SIZE" "$OUT"

# GPT layout: partition 1 = 2 MiB BIOS boot partition (GRUB core.img),
# partition 2 = FAT32 boot/ESP partition with kernel + GRUB files.
parted -s "$OUT" mklabel gpt
parted -s "$OUT" unit MiB mkpart BIOSBOOT 1 3
parted -s "$OUT" set 1 bios_grub on
if [[ "$NO_EFI" == "1" ]]; then
    parted -s "$OUT" unit MiB mkpart BOOT fat32 3 100%
else
    parted -s "$OUT" unit MiB mkpart ESP fat32 3 100%
    parted -s "$OUT" set 2 esp on
fi

LOOP="$(losetup --find --show --partscan "$OUT")"
for _ in $(seq 1 50); do
    [[ -b "${LOOP}p2" ]] && break
    sleep 0.1
done
[[ -b "${LOOP}p2" ]] || die "partition device ${LOOP}p2 did not appear"

mkfs.vfat -F32 -n ANNETTEOS "${LOOP}p2" >/dev/null
MNT="$(mktemp -d)"
mount "${LOOP}p2" "$MNT"
mkdir -p "$MNT/boot/grub"
cp "$ROOT/build/annette.elf" "$MNT/boot/annette.elf"
cp "$ROOT/iso/boot/grub/grub.cfg" "$MNT/boot/grub/grub.cfg"

GRUB_MODS="part_gpt part_msdos fat biosdisk normal multiboot2 all_video"
grub-install --target=i386-pc --boot-directory="$MNT/boot" \
    --modules="$GRUB_MODS" --no-floppy --recheck "$LOOP"

if [[ "$NO_EFI" != "1" ]]; then
    if [[ -d /usr/lib/grub/x86_64-efi ]]; then
        grub-install --target=x86_64-efi --efi-directory="$MNT" \
            --boot-directory="$MNT/boot" --no-nvram --removable \
            --modules="part_gpt part_msdos fat normal multiboot2 all_video"
    else
        echo "make_vm_disk: warning: /usr/lib/grub/x86_64-efi not found; creating a BIOS-only image" >&2
    fi
fi

sync
umount "$MNT"
rmdir "$MNT"
MNT=""
losetup -d "$LOOP"
LOOP=""

if [[ -n "${SUDO_UID:-}" ]]; then
    chown "$SUDO_UID:${SUDO_GID:-$SUDO_UID}" "$OUT"
fi

echo "make_vm_disk: created $OUT ($(stat -c%s "$OUT") bytes)"
echo "  boot it with: scripts/run_vm.sh --image $(realpath --relative-to="$ROOT" "$OUT" 2>/dev/null || echo "$OUT")"
