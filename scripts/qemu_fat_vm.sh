#!/usr/bin/env bash
# Create (if needed) a FAT12/16/32 disk image and boot AnnetteOS in QEMU
# with that image attached as an IDE disk.  The kernel mounts it as the
# writable filesystem, so shell writes, mkdir/mv, TCC source files and
# TinyCC-generated ELF programs persist on the image.
#
# Usage: scripts/qemu_fat_vm.sh [options]
#   --image FILE        FAT image path (default: build/annette_fat.img)
#   --size MB           image size in MiB when creating (default: 16)
#   --type 12|16|32     FAT type when creating (default: 16)
#   --label LABEL       volume label when creating (default: ANNETTE)
#   --dir DIR           seed the new image from DIR instead of the built-ins
#   --empty             create an empty image (skip built-in seed files)
#   --force             recreate the image even if it already exists
#   --create-only       create/seed the image and exit without booting QEMU
#   --export DIR        copy FAT contents to DIR after QEMU exits
#                       (default: <image-without-extension>.files)
#   --text              boot in text console mode
#   --nogui             disable automatic GUI startup
#   --headless          no graphical window; serial console on stdio
#   --mem SIZE          guest RAM (default: 128M)
#   -h, --help          show this help
#
# Examples:
#   scripts/qemu_fat_vm.sh --text
#   scripts/qemu_fat_vm.sh --type 32 --size 64 --label ANNETTE
#   scripts/qemu_fat_vm.sh --dir ./my_sources --headless
#   scripts/qemu_fat_vm.sh --create-only --force
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

IMAGE="${FAT_IMAGE:-$ROOT/build/annette_fat.img}"
SIZE="${FAT_SIZE:-16}"
TYPE="${FAT_TYPE:-16}"
LABEL="${FAT_LABEL:-ANNETTE}"
SEED_DIR=""
EMPTY=0
FORCE=0
CREATE_ONLY=0
EXPORT=""
MEM=""
PASS_ARGS=()
QEMU="${QEMU:-qemu-system-i386}"

usage() { sed -n '2,26p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; }
die() { printf 'qemu_fat_vm: %s\n' "$*" >&2; exit 1; }

while [[ $# -gt 0 ]]; do
    case "$1" in
        --image)
            [[ $# -ge 2 ]] || die "--image needs a file"
            IMAGE="$2"; shift ;;
        --size)
            [[ $# -ge 2 ]] || die "--size needs a value in MiB"
            SIZE="$2"; shift ;;
        --type)
            [[ $# -ge 2 ]] || die "--type needs 12, 16 or 32"
            TYPE="$2"; shift ;;
        --label)
            [[ $# -ge 2 ]] || die "--label needs a value"
            LABEL="$2"; shift ;;
        --dir)
            [[ $# -ge 2 ]] || die "--dir needs a directory"
            SEED_DIR="$2"; shift ;;
        --empty) EMPTY=1 ;;
        --force) FORCE=1 ;;
        --create-only) CREATE_ONLY=1 ;;
        --export)
            [[ $# -ge 2 ]] || die "--export needs a directory"
            EXPORT="$2"; shift ;;
        --mem)
            [[ $# -ge 2 ]] || die "--mem needs a size"
            MEM="$2"; shift ;;
        --text|--nogui|--headless)
            PASS_ARGS+=("$1") ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown option '$1' (try --help)" ;;
    esac
    shift
done

case "$TYPE" in 12|16|32) ;; *) die "--type must be 12, 16 or 32" ;; esac
[[ "$SIZE" =~ ^[0-9]+$ && "$SIZE" -ge 1 ]] || die "--size must be a positive integer (MiB)"
[[ -z "$SEED_DIR" || -d "$SEED_DIR" ]] || die "--dir '$SEED_DIR' is not a directory"

mkdir -p "$(dirname "$IMAGE")"
IMAGE="$(cd "$(dirname "$IMAGE")" && pwd)/$(basename "$IMAGE")"

if [[ -f "$IMAGE" && "$FORCE" == "0" ]]; then
    echo "qemu_fat_vm: reusing existing FAT image $IMAGE"
    [[ "$CREATE_ONLY" == "1" || -z "$SEED_DIR" ]] || \
        echo "qemu_fat_vm: note: --dir/--size/--type/--label only apply when creating; use --force to recreate" >&2
else
    command -v mkfs.fat >/dev/null 2>&1 || die "missing mkfs.fat (install dosfstools)"
    command -v mcopy >/dev/null 2>&1 || die "missing mcopy (install mtools)"

    rm -f "$IMAGE"
    ./scripts/make_fat_disk.sh --type "$TYPE" --size "$SIZE" --label "$LABEL" "$IMAGE"

    if [[ "$EMPTY" == "0" ]]; then
        export MTOOLS_SKIP_CHECK=1
        if [[ -n "$SEED_DIR" ]]; then
            if [[ -n "$(ls -A "$SEED_DIR" 2>/dev/null)" ]]; then
                mcopy -s -i "$IMAGE" "$SEED_DIR"/* ::/
            fi
        else
            # Built-in demo tree: README at the FAT root and a source folder
            # that can be compiled to a standalone ELF directly on the FAT disk.
            if [[ -f user/files/README.txt ]]; then
                mcopy -i "$IMAGE" user/files/README.txt ::/README.txt
            fi
            if [[ -f user/files/hello.c ]]; then
                mmd -i "$IMAGE" ::/src 2>/dev/null || true
                mcopy -i "$IMAGE" user/files/hello.c ::/src/hello.c
            fi
        fi
    fi
    echo "qemu_fat_vm: created $IMAGE (FAT$TYPE, ${SIZE} MiB, label $LABEL)"
fi

if [[ "$CREATE_ONLY" == "1" ]]; then
    echo "qemu_fat_vm: image ready; attach it with scripts/run_vm.sh --fat $IMAGE"
    exit 0
fi

if [[ ! -f build/annette.elf ]]; then
    make -j"$(nproc 2>/dev/null || echo 2)" all
fi

RUN_ARGS=(--fat "$IMAGE")
[[ -n "$EXPORT" ]] && RUN_ARGS+=(--fat-export "$EXPORT")
[[ -n "$MEM" ]] && RUN_ARGS+=(--mem "$MEM")
RUN_ARGS+=("${PASS_ARGS[@]}")

echo "qemu_fat_vm: booting AnnetteOS with $IMAGE"
exec ./scripts/run_vm.sh "${RUN_ARGS[@]}"
