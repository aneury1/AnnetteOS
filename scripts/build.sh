#!/usr/bin/env bash
# Convenience build wrapper around the Makefile.
#
# Usage: scripts/build.sh [options]
#   --iso             also build build/annetteos.iso
#   --clean           remove build/ before building
#   --cross PREFIX    use a cross toolchain prefix (e.g. i686-elf- or i686-annette-)
#   -j N, --jobs N    parallel jobs (default: nproc)
#   -h, --help        show this help
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

JOBS="$(nproc 2>/dev/null || echo 2)"
CROSS_PREFIX="${CROSS:-}"
DO_CLEAN=0
DO_ISO=0

usage() { sed -n '2,9p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; }

while [[ $# -gt 0 ]]; do
    case "$1" in
        --iso) DO_ISO=1 ;;
        --clean) DO_CLEAN=1 ;;
        --cross)
            [[ $# -ge 2 ]] || { echo "build.sh: --cross needs a prefix" >&2; exit 2; }
            CROSS_PREFIX="$2"; shift ;;
        -j|--jobs)
            [[ $# -ge 2 ]] || { echo "build.sh: $1 needs a number" >&2; exit 2; }
            JOBS="$2"; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "build.sh: unknown option '$1' (try --help)" >&2; exit 2 ;;
    esac
    shift
done

MAKE_ARGS=(-j"$JOBS")
[[ -n "$CROSS_PREFIX" ]] && MAKE_ARGS+=("CROSS=$CROSS_PREFIX")

if [[ "$DO_CLEAN" == "1" ]]; then
    echo "==> make clean"
    make clean
fi

echo "==> make ${MAKE_ARGS[*]} all"
make "${MAKE_ARGS[@]}" all

if [[ "$DO_ISO" == "1" ]]; then
    echo "==> scripts/make_iso.sh"
    SKIP_BUILD=1 CROSS="$CROSS_PREFIX" ./scripts/make_iso.sh
fi
