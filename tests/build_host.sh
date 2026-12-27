#!/bin/sh
# Build the PC test host from generated/ + runtime/ + tests/host_main.c.
# Usage: tests/build_host.sh <objdir> [extra CFLAGS...]   (run from the repo root)
# Compiles in parallel, only files whose object is missing or older than the source.
set -e
OBJ=$1; shift
mkdir -p "$OBJ"
CFLAGS="-std=c99 -D_POSIX_C_SOURCE=200809L -O1 -fno-strict-aliasing -g -Wall -Wextra -Wno-unused-label -Wno-unused-parameter -Iruntime -Isdk $*"
for f in generated/*.c runtime/sh4rt.c sdk/*.c tests/host_main.c tests/soft_raster.c; do
  o="$OBJ/$(basename "$f").o"
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ runtime/sh4rt.h -nt "$o" ] || [ generated/funcs.h -nt "$o" ]; then echo "$f"; fi
done | xargs -r -P4 -I{} sh -c "gcc $CFLAGS -c {} -o $OBJ/\$(basename {}).o"
gcc -o "$OBJ/host_test" "$OBJ"/*.o -lm -lpthread
echo "built $OBJ/host_test"
