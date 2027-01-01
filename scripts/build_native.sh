#!/usr/bin/env bash
# Builds the Windows starter and its trainer and Cheat Engine compatibility
# libraries with MinGW-w64.
# CI runs this; local builds and tests work without it, and the launcher then
# starts every program the old way. OUT names another folder than bin/.
set -euo pipefail
cd "$(dirname "$0")/.."
out="${OUT:-bin}"
mkdir -p "$out"
"${CC:-x86_64-w64-mingw32-gcc}" -O2 -s -Wall -Wextra -Werror -static-libgcc \
  -o "$out"/gcm-start.exe native/gcm_start.c -lshell32 -luser32 -ladvapi32
"${CC:-x86_64-w64-mingw32-gcc}" -O2 -s -Wall -Wextra -Werror -static-libgcc -shared \
  -o "$out"/gcm-pipewait.dll native/gcm_pipewait.c
"${CC:-x86_64-w64-mingw32-gcc}" -O2 -s -Wall -Wextra -Werror -static-libgcc -shared \
  -o "$out"/gcm-ce-context.dll native/gcm_ce_context.c
echo "Built gcm-start.exe, gcm-pipewait.dll and gcm-ce-context.dll in $out"
