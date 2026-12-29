#!/usr/bin/env bash
# Write the AnnetteOS hybrid ISO to a USB stick (or other raw block device).
# The image boots on BIOS and UEFI machines and includes the GRUB menu.
#
# Usage: scripts/install_usb.sh [options] /dev/sdX
#   --iso FILE      ISO to write (default: build/annetteos.iso; built if missing)
#   --no-build      fail instead of building the ISO when it is missing
#   -y, --yes       do not ask for confirmation (DANGEROUS)
#   -h, --help      show this help
#
# WARNING: everything on the target device is erased.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

ISO="${ISO_OUT:-$ROOT/build/annetteos.iso}"
NO_BUILD=0
ASSUME_YES=0
DEV=""

usage() { sed -n '2,11p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; }
die() { printf 'install_usb: %s\n' "$*" >&2; exit 1; }

while [[ $# -gt 0 ]]; do
    case "$1" in
        --iso)
            [[ $# -ge 2 ]] || { echo "install_usb.sh: --iso needs a file" >&2; exit 2; }
            ISO="$2"; shift ;;
        --no-build) NO_BUILD=1 ;;
        -y|--yes) ASSUME_YES=1 ;;
        -h|--help) usage; exit 0 ;;
        -*) echo "install_usb.sh: unknown option '$1' (try --help)" >&2; exit 2 ;;
        *)
            [[ -z "$DEV" ]] || { echo "install_usb.sh: only one target device allowed" >&2; exit 2; }
            DEV="$1" ;;
    esac
    shift
done

if [[ -z "$DEV" ]]; then
    usage
    echo
    echo "Available block devices:"
    if command -v lsblk >/dev/null 2>&1; then lsblk -d -o NAME,SIZE,MODEL,TRAN 2>/dev/null || true; fi
    exit 2
fi
[[ -b "$DEV" ]] || die "'$DEV' is not a block device"

# Refuse partitions and mounted devices; require a whole-disk target.
if command -v lsblk >/dev/null 2>&1; then
    TYPE="$(lsblk -dno TYPE "$DEV" 2>/dev/null | tr -d '[:space:]' || true)"
    if [[ "$TYPE" == "part" ]]; then
        PARENT="$(lsblk -no PKNAME "$DEV" 2>/dev/null | head -n1 | tr -d '[:space:]' || true)"
        die "'$DEV' is a partition; pass the whole disk${PARENT:+ (/dev/$PARENT)} instead"
    fi
    if lsblk -no MOUNTPOINT "$DEV" 2>/dev/null | grep -q '[^[:space:]]' ||
       lsblk -no MOUNTPOINT "${DEV}"* 2>/dev/null | grep -q '[^[:space:]]'; then
        die "'$DEV' (or one of its partitions) is mounted; unmount it first"
    fi
fi

if [[ ! -f "$ISO" ]]; then
    if [[ "$NO_BUILD" == "1" ]]; then
        die "ISO '$ISO' not found (remove --no-build or run scripts/make_iso.sh)"
    fi
    echo "install_usb: $ISO not found, building it..."
    ./scripts/make_iso.sh
fi
[[ -f "$ISO" ]] || die "ISO '$ISO' not found"

echo "Target device:"
if command -v lsblk >/dev/null 2>&1; then
    lsblk -d -o NAME,SIZE,MODEL,TRAN "$DEV" 2>/dev/null || lsblk -d "$DEV" || true
fi
echo "Image: $ISO ($(stat -c%s "$ISO" 2>/dev/null || wc -c < "$ISO") bytes)"
echo
echo "WARNING: ALL DATA on $DEV will be permanently erased!"
if [[ "$ASSUME_YES" != "1" ]]; then
    read -r -p "Type YES (uppercase) to continue: " ANSWER
    [[ "$ANSWER" == "YES" ]] || { echo "Aborted."; exit 1; }
fi

if [[ "$EUID" -ne 0 ]]; then
    command -v sudo >/dev/null 2>&1 || die "need root privileges (sudo not found)"
    SUDO=(sudo)
else
    SUDO=()
fi

"${SUDO[@]}" dd if="$ISO" of="$DEV" bs=4M status=progress conv=fsync
sync
echo
echo "Done. '$DEV' now boots AnnetteOS on BIOS and UEFI machines (select the USB device in the boot menu)."
