#!/usr/bin/env bash
# Run AnnetteOS in QEMU (TCG, or KVM when /dev/kvm is accessible).
#
# Usage: scripts/run_vm.sh [options]
#   --iso               boot build/annetteos.iso like a real CD/DVD (builds it if needed)
#   --image FILE        boot a raw disk image created by scripts/make_vm_disk.sh
#   --text              kernel mode: force text console (passes "text")
#   --nogui             kernel mode: start in framebuffer/text console without GUI
#   --headless          no graphical window; serial console on stdio
#   --mem SIZE          guest RAM (default: 128M)
#   -h, --help          show this help
#
# Environment: QEMU (binary, default qemu-system-i386), MEM, ISO_OUT.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

QEMU="${QEMU:-qemu-system-i386}"
MEM="${MEM:-128M}"
MODE=kernel
APPEND=""
HEADLESS=0
ISO="${ISO_OUT:-$ROOT/build/annetteos.iso}"
IMAGE=""

usage() { sed -n '2,13p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; }

while [[ $# -gt 0 ]]; do
    case "$1" in
        --iso) MODE=iso ;;
        --image)
            [[ $# -ge 2 ]] || { echo "run_vm.sh: --image needs a file" >&2; exit 2; }
            MODE=image; IMAGE="$2"; shift ;;
        --text) APPEND="$APPEND text" ;;
        --nogui) APPEND="$APPEND nogui" ;;
        --headless) HEADLESS=1 ;;
        --mem)
            [[ $# -ge 2 ]] || { echo "run_vm.sh: --mem needs a size" >&2; exit 2; }
            MEM="$2"; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "run_vm.sh: unknown option '$1' (try --help)" >&2; exit 2 ;;
    esac
    shift
done

APPEND="${APPEND# }"

command -v "$QEMU" >/dev/null 2>&1 || {
    echo "run_vm.sh: '$QEMU' not found (install qemu-system-x86 or run ./setup_cachy.sh)" >&2
    exit 1
}

# Fall back to headless mode when there is no display server.
if [[ "$HEADLESS" == "0" && -z "${DISPLAY:-}" && -z "${WAYLAND_DISPLAY:-}" ]]; then
    echo "run_vm.sh: no DISPLAY/WAYLAND_DISPLAY found, using --headless" >&2
    HEADLESS=1
fi

QEMU_ARGS=(-m "$MEM" -vga std -nic user,model=rtl8139 -no-reboot)

if [[ -r /dev/kvm && -w /dev/kvm ]]; then
    QEMU_ARGS+=(-enable-kvm -cpu host)
fi

case "$MODE" in
    kernel)
        if [[ ! -f build/annette.elf ]]; then
            make -j"$(nproc 2>/dev/null || echo 2)" all
        fi
        QEMU_ARGS+=(-kernel build/annette.elf)
        if [[ -n "${APPEND// /}" ]]; then
            QEMU_ARGS+=(-append "$APPEND")
        fi
        ;;
    iso)
        if [[ ! -f "$ISO" ]]; then
            echo "run_vm.sh: $ISO not found, building it..."
            ./scripts/make_iso.sh
        fi
        QEMU_ARGS+=(-cdrom "$ISO" -boot d)
        if [[ -n "${APPEND// /}" ]]; then
            echo "run_vm.sh: note: --text/--nogui are ignored in --iso mode (use the GRUB menu)" >&2
        fi
        ;;
    image)
        [[ -f "$IMAGE" ]] || { echo "run_vm.sh: disk image '$IMAGE' not found" >&2; exit 1; }
        QEMU_ARGS+=(-drive "file=$IMAGE,format=raw,if=ide" -boot c)
        if [[ -n "${APPEND// /}" ]]; then
            echo "run_vm.sh: note: --text/--nogui are ignored in --image mode (use the GRUB menu)" >&2
        fi
        ;;
esac

if [[ "$HEADLESS" == "1" ]]; then
    QEMU_ARGS+=(-display none -serial stdio)
else
    mkdir -p build
    QEMU_ARGS+=(-serial "file:$ROOT/build/serial.log")
fi

printf 'run_vm.sh: %s' "$QEMU"
printf ' %q' "${QEMU_ARGS[@]}"
printf '\n'
if [[ "$HEADLESS" == "0" ]]; then
    printf 'run_vm.sh: kernel log is written to build/serial.log\n'
fi
exec "$QEMU" "${QEMU_ARGS[@]}"
