#!/bin/sh
# Builds d3d11.dll (32-bit) with mingw-w64.
set -e
cd "$(dirname "$0")"
mkdir -p dist
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Wno-unused-parameter -shared -static-libgcc \
  -o dist/d3d11.dll src/proxy.c src/dxbc.c src/exports.def -luuid -ldxguid
i686-w64-mingw32-strip dist/d3d11.dll
cp resolution-fixes.ini dist/
