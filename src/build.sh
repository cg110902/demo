#!/bin/bash
# 在 Linux 上用 mingw-w64 交叉编译（我这边用的就是这个）
set -e
x86_64-w64-mingw32-windres app.rc -O coff -o app.res
x86_64-w64-mingw32-g++ -O2 -std=c++17 main.cpp gui.cpp app.res -o JX3AutoNav.exe \
  -lgdi32 -lgdiplus -lole32 -luser32 -lshlwapi -lwinmm -lcomctl32 \
  -static -static-libgcc -static-libstdc++
echo "OK -> JX3AutoNav.exe"
