#!/usr/bin/env bash
# Copy every file from a FAT disk image into a host folder.
#
# Usage: scripts/export_fat.sh <fat.img> [output-dir]
#   output-dir defaults to $FAT_EXPORT_DIR, or <image-without-extension>.files
#   Relative paths inside the image are preserved.
#
# Requires mtools (mcopy) from the same package used by scripts/make_fat_disk.sh.
set -euo pipefail

die() { printf 'export_fat: %s\n' "$*" >&2; exit 1; }

[[ $# -ge 1 && $# -le 2 ]] || die "usage: export_fat.sh <fat.img> [output-dir]"
IMAGE="$1"
[[ -f "$IMAGE" ]] || die "image '$IMAGE' not found"

if [[ $# -ge 2 ]]; then
    OUT="$2"
elif [[ -n "${FAT_EXPORT_DIR:-}" ]]; then
    OUT="$FAT_EXPORT_DIR"
else
    case "$IMAGE" in
        */*) dir="${IMAGE%/*}"; [[ -n "$dir" ]] || dir="/" ;;
        *)   dir="." ;;
    esac
    file="${IMAGE##*/}"
    stem="${file%.*}"
    [[ "$stem" != "$file" ]] || stem="$file"
    OUT="${dir%/}/${stem}.files"
fi

command -v mcopy >/dev/null 2>&1 || die "missing mcopy (install mtools)"

mkdir -p "$OUT"
# Export into the folder, replacing previously exported files but keeping
# unrelated files. If the image is empty mcopy reports "not found"; that is OK.
set +e
err="$(MTOOLS_SKIP_CHECK=1 mcopy -s -n -i "$IMAGE" '::/*' "$OUT/" 2>&1)"
rc=$?
set -e
if [[ $rc -ne 0 ]]; then
    if [[ "$err" == *'not found'* || "$err" == *'No such file'* ]]; then
        :
    else
        printf '%s\n' "$err" >&2
        die "failed to export '$IMAGE' (mcopy exit $rc)"
    fi
fi

printf 'export_fat: copied %s -> %s\n' "$IMAGE" "$OUT"
