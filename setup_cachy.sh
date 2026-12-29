#!/usr/bin/env bash
# Install AnnetteOS build, ISO and QEMU dependencies on CachyOS / Arch Linux.
#
# Usage: ./setup_cachy.sh [options]
#   --cross       also build the optional i686-elf cross toolchain
#   --kvm         add the invoking user to the 'kvm' group (re-login required)
#   -y, --yes     pass --noconfirm to pacman
#   -h, --help    show this help
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PACKAGES=(
    base-devel
    gcc
    gcc-multilib
    lib32-gcc-libs
    binutils
    nasm
    grub
    xorriso
    mtools
    dosfstools
    parted
    qemu-system-x86
    qemu-ui-gtk
    qemu-ui-sdl
    qemu-audio-pa
    edk2-ovmf
    python3
    curl
    xz
    flex
    bison
    texinfo
    gmp
    mpfr
    libmpc
)

BUILD_CROSS=0
ADD_KVM=0
ASSUME_YES=0

usage() { sed -n '2,8p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; }
die() { printf 'setup_cachy: %s\n' "$*" >&2; exit 1; }

while [[ $# -gt 0 ]]; do
    case "$1" in
        --cross) BUILD_CROSS=1 ;;
        --kvm) ADD_KVM=1 ;;
        -y|--yes) ASSUME_YES=1 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "setup_cachy: unknown option '$1' (try --help)" >&2; exit 2 ;;
    esac
    shift
done

command -v pacman >/dev/null 2>&1 || die "pacman not found - this script is for CachyOS/Arch Linux only"
if [[ -r /etc/os-release ]]; then
    # shellcheck disable=SC1091
    . /etc/os-release
    echo "Detected: ${PRETTY_NAME:-unknown} (pacman-based)"
fi

SUDO=()
if [[ "$EUID" -ne 0 ]]; then
    command -v sudo >/dev/null 2>&1 || die "sudo not found and not running as root"
    SUDO=(sudo)
fi

echo "Installing ${#PACKAGES[@]} packages with pacman:"
echo "  ${PACKAGES[*]}"
PACMAN_ARGS=(-S --needed)
[[ "$ASSUME_YES" == "1" ]] && PACMAN_ARGS+=(--noconfirm)
"${SUDO[@]}" pacman "${PACMAN_ARGS[@]}" "${PACKAGES[@]}"

# Verify 32-bit compilation works (gcc-multilib + lib32-gcc-libs).
TMPDIR_TEST="$(mktemp -d)"
trap 'rm -rf "$TMPDIR_TEST"' EXIT
if printf 'int main(void){return 0;}\n' > "$TMPDIR_TEST/t.c" &&
   gcc -m32 "$TMPDIR_TEST/t.c" -o "$TMPDIR_TEST/t" 2>/dev/null; then
    echo "OK: host gcc -m32 compiles and links."
else
    echo "WARNING: gcc -m32 test failed; check gcc-multilib / lib32-gcc-libs." >&2
fi
rm -rf "$TMPDIR_TEST"
trap - EXIT

if [[ "$BUILD_CROSS" == "1" ]]; then
    echo "==> building optional i686-elf cross toolchain"
    "$ROOT/toolchain/build-toolchain.sh"
fi

if [[ "$ADD_KVM" == "1" ]]; then
    TARGET_USER="${SUDO_USER:-$USER}"
    if getent group kvm >/dev/null 2>&1; then
        if id -nG "$TARGET_USER" | tr ' ' '\n' | grep -qx kvm; then
            echo "User '$TARGET_USER' is already in the 'kvm' group."
        else
            "${SUDO[@]}" usermod -aG kvm "$TARGET_USER"
            echo "Added '$TARGET_USER' to the 'kvm' group - log out and back in to use KVM."
        fi
    else
        echo "Note: no 'kvm' group found; load the module with 'sudo modprobe kvm_intel' or 'kvm_amd'."
    fi
fi

cat <<EOF

setup_cachy: done.

Next steps:
  make -j\$(nproc)              # build kernel + userland + embedded initrd
  ./scripts/run_vm.sh           # boot in QEMU (graphics)
  ./scripts/run_vm.sh --text    # boot to the text console
  ./scripts/make_iso.sh         # create build/annetteos.iso (BIOS + UEFI)
  ./scripts/run_vm.sh --iso     # boot the ISO in QEMU
  sudo ./scripts/install_usb.sh /dev/sdX   # write the ISO to a USB stick
  ./scripts/new_program.sh myprog          # scaffold a userland program
EOF
