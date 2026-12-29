#!/usr/bin/env bash
# Build a bootable/installable hybrid ISO for AnnetteOS.
#
# The resulting image boots on BIOS and (when GRUB's x86_64-efi modules are
# installed) on UEFI systems, from a CD/DVD, a VM, or a USB stick written
# with dd (see scripts/install_usb.sh).
#
# Environment overrides:
#   ISO_OUT=path        output ISO path (default: build/annetteos.iso)
#   GRUB_DIR=path       GRUB module directory (default: auto-detected)
#   XORRISO=path        xorriso binary passed to grub-mkrescue
#   CROSS=prefix        cross toolchain prefix passed to make
#   SKIP_BUILD=1        do not run make (use existing build/annette.elf)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

ISO="${ISO_OUT:-$ROOT/build/annetteos.iso}"
STAGE="$ROOT/build/iso"
GRUB_DIR="${GRUB_DIR:-}"
XORRISO="${XORRISO:-}"

die() { printf 'make_iso: %s\n' "$*" >&2; exit 1; }
need() { command -v "$1" >/dev/null 2>&1 || die "missing '$1' (install it with ./setup_cachy.sh)"; }

need grub-mkrescue
need xorriso

if [[ "${SKIP_BUILD:-0}" != "1" ]]; then
    make -j"$(nproc 2>/dev/null || echo 2)" ${CROSS:+CROSS="$CROSS"} all
fi
[[ -f "$ROOT/build/annette.elf" ]] || die "build/annette.elf not found; run 'make' first"

# When GRUB is installed normally (with modules in /usr/lib/grub/<platform>),
# let grub-mkrescue discover all available platforms (BIOS + UEFI) itself.
# GRUB_DIR can point either to a platform directory (contains modinfo.sh) or
# to a directory that contains i386-pc/.
if [[ -z "$GRUB_DIR" && ! -f /usr/lib/grub/i386-pc/modinfo.sh ]]; then
    for d in /usr/lib/grub/i386-pc /usr/share/grub/i386-pc /usr/local/lib/grub/i386-pc; do
        if [[ -f "$d/modinfo.sh" ]]; then GRUB_DIR="$d"; break; fi
    done
fi
if [[ -n "$GRUB_DIR" ]]; then
    if [[ -f "$GRUB_DIR/i386-pc/modinfo.sh" ]]; then
        GRUB_DIR="$GRUB_DIR/i386-pc"
    elif [[ ! -f "$GRUB_DIR/modinfo.sh" ]]; then
        die "GRUB_DIR=$GRUB_DIR is not a GRUB module directory (missing modinfo.sh)"
    fi
fi

# Stage the ISO tree.
rm -rf "$STAGE"
mkdir -p "$STAGE/boot/grub"
cp "$ROOT/build/annette.elf" "$STAGE/boot/annette.elf"
cp "$ROOT/iso/boot/grub/grub.cfg" "$STAGE/boot/grub/grub.cfg"

# Mirror any extra payload from iso/ (everything except the boot directory).
if [[ -d "$ROOT/iso" ]]; then
    while IFS= read -r -d '' entry; do
        cp -a "$entry" "$STAGE/"
    done < <(find "$ROOT/iso" -mindepth 1 -maxdepth 1 ! -name boot -print0)
fi

mkdir -p "$(dirname "$ISO")"

ARGS=(-o "$ISO" --locales= --themes= --fonts=)
[[ -n "$GRUB_DIR" ]] && ARGS+=(-d "$GRUB_DIR")
[[ -n "$XORRISO" ]] && ARGS+=(--xorriso="$XORRISO")

printf 'make_iso: creating %s ...\n' "$ISO"
if ! grub-mkrescue "${ARGS[@]}" "$STAGE" -- -volid ANNETTEOS; then
    die "grub-mkrescue failed"
fi

SIZE="$(stat -c%s "$ISO" 2>/dev/null || wc -c < "$ISO")"
printf 'make_iso: built %s (%s bytes)\n' "$ISO" "$SIZE"
printf '  BIOS/UEFI: boot the ISO in a VM or CD/DVD, or write it to a USB stick with\n'
printf '             sudo dd if=%s of=/dev/sdX bs=4M status=progress conv=fsync\n' "$ISO"
