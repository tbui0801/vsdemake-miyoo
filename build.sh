#!/bin/sh
# Builds the Miyoo game (ARM, glibc 2.28: libpadsp.so must be able to preload) and a Windows copy for screenshots.
set -e
cd "$(dirname "$0")"
ZIG=${ZIG:-$(command -v zig || ls -d "$LOCALAPPDATA"/Programs/zig-*/zig.exe 2>/dev/null | tail -1)}
[ -n "$ZIG" ] || { echo "Zig is missing: get it from https://ziglang.org"; exit 1; }
SRC="$(ls src/core/*.c src/game/*.c) src/main.c src/platform/miyoo/vs_platform_miyoo.c"
mkdir -p build
"$ZIG" cc -target arm-linux-gnueabihf.2.28 -mcpu=cortex_a7 -O3 -ffast-math -fno-sanitize=all -std=gnu99 -w -s -Isrc $SRC -lm -lpthread -o build/vsdemake & A=$!
"$ZIG" cc -target x86_64-windows-gnu -O2 -std=gnu99 -w -Isrc $SRC -lm -lpthread -o build/vsdemake.exe & B=$!
wait $A; wait $B
ls -la build
