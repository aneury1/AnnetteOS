#!/usr/bin/env bash
# Create a FAT12/FAT16/FAT32 disk image for AnnetteOS (and mtools/QEMU).
#
# Usage: scripts/make_fat_disk.sh [options] <output.img>
#   --type 12|16|32   FAT type (default: 16)
#   --size MB         image size in MiB (default: 16; use >=33 for FAT32)
#   --label LABEL     volume label (default: ANNETTE)
#   --dir DIR         copy files from DIR into the image root (optional)
#
# Boot with the image attached as an IDE disk:
#   ./scripts/run_vm.sh --text --fat build/fat.img
# Inspect it from the host with mtools:
#   mdir -i build/fat.img ::/
set -euo pipefail

TYPE=16
SIZE=16
LABEL=ANNETTE
SRC=""
OUT=""

die() { printf 'make_fat_disk: %s\n' "$*" >&2; exit 1; }

while [[ $# -gt 0 ]]; do
    case "$1" in
        --type) TYPE="${2:-}"; shift ;;
        --size) SIZE="${2:-}"; shift ;;
        --label) LABEL="${2:-}"; shift ;;
        --dir) SRC="${2:-}"; shift ;;
        -h|--help) sed -n '2,14p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
        -*) die "unknown option '$1'" ;;
        *) [[ -z "$OUT" ]] || die "multiple output files"; OUT="$1" ;;
    esac
    shift
done

[[ -n "$OUT" ]] || die "missing output image (try --help)"
case "$TYPE" in 12|16|32) ;; *) die "--type must be 12, 16 or 32" ;; esac
[[ "$SIZE" =~ ^[0-9]+$ && "$SIZE" -ge 1 ]] || die "--size must be a positive integer (MiB)"
command -v mkfs.fat >/dev/null 2>&1 || die "missing mkfs.fat (install dosfstools)"
[[ -z "$SRC" || -d "$SRC" ]] || die "--dir '$SRC' is not a directory"

mkdir -p "$(dirname "$OUT")"
rm -f "$OUT"
mkfs.fat -F "$TYPE" -n "$LABEL" -C "$OUT" "$((SIZE * 1024))" >/dev/null

if [[ -n "$SRC" ]] && [[ -n "$(ls -A "$SRC")" ]]; then
    command -v mcopy >/dev/null 2>&1 || die "missing mcopy (install mtools)"
    MTOOLS_SKIP_CHECK=1 mcopy -s -i "$OUT" "$SRC"/* ::/
fi

printf 'make_fat_disk: created %s (FAT%s, %s MiB, label %s)\n' "$OUT" "$TYPE" "$SIZE" "$LABEL"
