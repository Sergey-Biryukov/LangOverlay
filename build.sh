#!/bin/sh
# Cross-compile on Linux with mingw-w64 (apt install g++-mingw-w64-x86-64)
set -e
x86_64-w64-mingw32-windres res.rc -O coff -o res.o
x86_64-w64-mingw32-g++ -O2 -s -municode -mwindows -Wall main.cpp res.o -o LangOverlay.exe \
  -luser32 -lgdi32 -lgdiplus -lshell32 -ladvapi32 -static
