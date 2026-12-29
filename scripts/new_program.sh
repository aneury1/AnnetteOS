#!/usr/bin/env bash
# Scaffold a new AnnetteOS userland program in user/programs/<name>.c.
#
# Usage: scripts/new_program.sh [--data] <name>
#   --data    also create user/files/<name>.txt (readable inside the OS)
#
# The program is built automatically by `make` as build/user/<name>.bin
# and packed into the initrd; run it inside AnnetteOS with: run <name> [args]
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WITH_DATA=0
NAME=""

usage() { sed -n '2,8p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; }

while [[ $# -gt 0 ]]; do
    case "$1" in
        --data) WITH_DATA=1 ;;
        -h|--help) usage; exit 0 ;;
        -*) echo "new_program.sh: unknown option '$1' (try --help)" >&2; exit 2 ;;
        *)
            [[ -z "$NAME" ]] || { echo "new_program.sh: only one program name allowed" >&2; exit 2; }
            NAME="$1" ;;
    esac
    shift
done

if [[ -z "$NAME" ]]; then
    usage; exit 2
fi
if [[ ! "$NAME" =~ ^[a-z][a-z0-9_]*$ ]]; then
    echo "new_program.sh: name must be lowercase letters, digits and '_' and start with a letter" >&2
    exit 2
fi

TARGET="$ROOT/user/programs/$NAME.c"
if [[ -f "$TARGET" ]]; then
    echo "new_program.sh: $TARGET already exists" >&2
    exit 1
fi

mkdir -p "$ROOT/user/programs" "$ROOT/user/files"
cat > "$TARGET" <<EOF
/* $NAME - AnnetteOS userland program (built as $NAME.bin, run with: run $NAME). */
#include "annette.h"

int main(const char *args) {
    printf("$NAME: hello from AnnetteOS userland!\\n");
    if (args && args[0]) {
        printf("  arguments: %s\\n", args);
    }
    printf("  uptime: %u ms (%u ticks)\\n", sys_uptime_ms(), sys_ticks());

    annette_sysinfo_t info;
    if (sys_getinfo(&info) == 0) {
        printf("  os: %s %s, video: %s (%ux%u, %u bpp)\\n",
               info.os_name, info.os_version, info.video_name,
               info.video_width, info.video_height, info.video_bpp);
    }
    return 0;
}
EOF

if [[ "$WITH_DATA" == "1" ]]; then
    cat > "$ROOT/user/files/$NAME.txt" <<EOF
Hello from $NAME's data file!
EOF
fi

echo "Created $TARGET"
if [[ "$WITH_DATA" == "1" ]]; then
    echo "Created $ROOT/user/files/$NAME.txt (visible as '$NAME.txt' inside AnnetteOS)"
fi
cat <<EOF

Next steps:
  make                     # builds build/user/$NAME.bin and repacks build/initrd.img
  scripts/run_vm.sh        # boot and type: run $NAME hello world
EOF
