@echo off
REM 在 Windows 上用 MinGW-w64 (MSYS2 / w64devkit) 编译
REM 需要把 mingw64\bin 加到 PATH，然后在本目录双击运行
windres app.rc -O coff -o app.res
g++ -O2 -std=c++17 main.cpp gui.cpp app.res -o JX3AutoNav.exe -lgdi32 -lgdiplus -lole32 -luser32 -lshlwapi -lwinmm -lcomctl32 -static -static-libgcc -static-libstdc++
if %errorlevel%==0 (echo OK -^> JX3AutoNav.exe) else (echo BUILD FAILED)
pause
