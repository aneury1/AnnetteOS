#!/usr/bin/env bash
# Build a bare-metal i686-elf cross toolchain (binutils + gcc + libgcc) for
# AnnetteOS into toolchain/i686-elf/.
#
# Usage: toolchain/build-toolchain.sh [--force] [--jobs N]
# Environment overrides:
#   BINUTILS_VERSION (default 2.45), GCC_VERSION (default 15.1.0)
#   PREFIX (default: <repo>/toolchain/i686-elf), JOBS
#   SRC_DIR (default: <repo>/toolchain/src), BUILD_DIR (default: <repo>/toolchain/build)
#
# After building, either pass CROSS=i686-elf- and add
# toolchain/i686-elf/bin to PATH, or simply use CROSS=i686-annette- with
# tools/ in PATH (the wrappers detect the local toolchain automatically).
#
# Requirements on CachyOS/Arch: base-devel flex bison texinfo gmp mpfr libmpc
# curl xz (all installed by ./setup_cachy.sh).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TARGET=i686-elf
BINUTILS_VERSION="${BINUTILS_VERSION:-2.45}"
GCC_VERSION="${GCC_VERSION:-15.1.0}"
PREFIX="${PREFIX:-$ROOT/toolchain/$TARGET}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 2)}"
SRC_DIR="${SRC_DIR:-$ROOT/toolchain/src}"
BUILD_DIR="${BUILD_DIR:-$ROOT/toolchain/build}"
FORCE=0

usage() { sed -n '2,15p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; }
die() { printf 'build-toolchain: %s\n' "$*" >&2; exit 1; }

while [[ $# -gt 0 ]]; do
    case "$1" in
        --force) FORCE=1 ;;
        -j|--jobs)
            [[ $# -ge 2 ]] || { echo "build-toolchain.sh: $1 needs a number" >&2; exit 2; }
            JOBS="$2"; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "build-toolchain.sh: unknown option '$1' (try --help)" >&2; exit 2 ;;
    esac
    shift
done

for t in gcc g++ make flex bison makeinfo curl tar xz; do
    command -v "$t" >/dev/null 2>&1 || die "missing host tool '$t' (run ./setup_cachy.sh)"
done

if [[ -x "$PREFIX/bin/$TARGET-gcc" && "$FORCE" != "1" ]]; then
    echo "build-toolchain: $PREFIX/bin/$TARGET-gcc already exists (use --force to rebuild)"
    "$PREFIX/bin/$TARGET-gcc" --version | head -n1
    exit 0
fi

download() {
    local url="$1" fallback="$2" out="$3"
    if [[ -f "$out" ]]; then
        echo "build-toolchain: using cached $out"
        return 0
    fi
    local local_cache="$ROOT/crosscompiler/$(basename "$out")"
    if [[ -f "$local_cache" ]]; then
        echo "build-toolchain: using local archive $local_cache"
        cp "$local_cache" "$out"
        return 0
    fi
    echo "build-toolchain: downloading $url"
    if ! curl -fL --retry 3 -o "$out.part" "$url"; then
        echo "build-toolchain: primary download failed, trying $fallback"
        curl -fL --retry 3 -o "$out.part" "$fallback"
    fi
    mv "$out.part" "$out"
}

mkdir -p "$SRC_DIR" "$BUILD_DIR" "$PREFIX"

BINUTILS_TAR="$SRC_DIR/binutils-$BINUTILS_VERSION.tar.xz"
GCC_TAR="$SRC_DIR/gcc-$GCC_VERSION.tar.xz"
download "https://ftp.gnu.org/gnu/binutils/binutils-$BINUTILS_VERSION.tar.xz" \
         "https://mirrors.kernel.org/gnu/binutils/binutils-$BINUTILS_VERSION.tar.xz" \
         "$BINUTILS_TAR"
download "https://ftp.gnu.org/gnu/gcc/gcc-$GCC_VERSION/gcc-$GCC_VERSION.tar.xz" \
         "https://mirrors.kernel.org/gnu/gcc/gcc-$GCC_VERSION/gcc-$GCC_VERSION.tar.xz" \
         "$GCC_TAR"

echo "==> extracting sources"
rm -rf "$SRC_DIR/binutils-$BINUTILS_VERSION" "$SRC_DIR/gcc-$GCC_VERSION"
tar -xf "$BINUTILS_TAR" -C "$SRC_DIR"
tar -xf "$GCC_TAR" -C "$SRC_DIR"

echo "==> building binutils $BINUTILS_VERSION for $TARGET"
rm -rf "$BUILD_DIR/binutils"
mkdir -p "$BUILD_DIR/binutils"
(
    cd "$BUILD_DIR/binutils"
    "$SRC_DIR/binutils-$BINUTILS_VERSION/configure" \
        --target="$TARGET" --prefix="$PREFIX" \
        --with-sysroot --disable-nls --disable-werror \
        --disable-gdb --disable-sim --disable-libdecnumber --disable-readline
    make -j"$JOBS"
    make install
)

echo "==> building gcc $GCC_VERSION (C + libgcc) for $TARGET"
rm -rf "$BUILD_DIR/gcc"
mkdir -p "$BUILD_DIR/gcc"
(
    cd "$BUILD_DIR/gcc"
    # Pin the host C++ dialect to C++14. Newer host compilers default to
    # C++20 where u8"" literals become char8_t and break GCC 15's libcody,
    # while libcody's configure rejects an explicit -std=c++11 in CXXFLAGS.
    CXX="g++ -std=gnu++14" \
    "$SRC_DIR/gcc-$GCC_VERSION/configure" \
        --target="$TARGET" --prefix="$PREFIX" \
        --disable-nls --enable-languages=c --without-headers --with-newlib \
        --disable-shared --disable-threads --disable-libssp --disable-libgomp \
        --disable-libatomic --disable-libquadmath --disable-decimal-float \
        --disable-libstdcxx --disable-libsanitizer --disable-libvtv \
        --with-arch=i686
    make -j"$JOBS" all-gcc
    make -j"$JOBS" all-target-libgcc
    make install-gcc
    make install-target-libgcc
)

[[ -x "$PREFIX/bin/$TARGET-gcc" ]] || die "toolchain build finished but $PREFIX/bin/$TARGET-gcc is missing"

cat <<EOF

build-toolchain: done! Toolchain installed in $PREFIX

Use it with:
  export PATH="$ROOT/tools:\$PATH"
  make CROSS=i686-annette- clean all

or directly:
  export PATH="$PREFIX/bin:\$PATH"
  make CROSS=i686-elf- clean all
EOF
