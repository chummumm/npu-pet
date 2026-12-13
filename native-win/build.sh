#!/usr/bin/env bash
set -euo pipefail

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SRC_DIR/.." && pwd)"
BUILD_DIR="$SRC_DIR/build-x64"
XWIN="${XWIN_DIR:-/root/.cache/ai-light-build/xwin/xwin}"
OV_SDK="${OV_SDK_DIR:-$ROOT/.sdk/openvino_genai_windows_2026.5.1.0_x86_64/runtime}"

mkdir -p "$BUILD_DIR"

COMMON_INC=(
  /imsvc "$XWIN/crt/include"
  /imsvc "$XWIN/sdk/include/ucrt"
  /imsvc "$XWIN/sdk/include/um"
  /imsvc "$XWIN/sdk/include/shared"
  /I "$OV_SDK/include"
  /I "$SRC_DIR/src"
  /I "$SRC_DIR/third_party/sqlite"
)

CXXFLAGS=(
  -m64
  /std:c++20
  /EHsc
  /O2
  /MT
  /utf-8
  /W3
  /DUNICODE
  /D_UNICODE
  /DNOMINMAX
  /DWINVER=0x0A00
  /D_WIN32_WINNT=0x0A00
  "${COMMON_INC[@]}"
)

# Compile embedded SQLite3 amalgamation once (cached in build-x64/sqlite3.obj)
SQLITE_OBJ="$BUILD_DIR/sqlite3.obj"
if [ ! -f "$SQLITE_OBJ" ] || [ "$SRC_DIR/third_party/sqlite/sqlite3.c" -nt "$SQLITE_OBJ" ]; then
  echo "  [CC]  third_party/sqlite/sqlite3.c"
  clang-cl -m64 /O2 /MT /W0 \
    /DSQLITE_THREADSAFE=1 \
    /DSQLITE_OMIT_LOAD_EXTENSION=1 \
    /DSQLITE_ENABLE_FTS5=0 \
    /DWINVER=0x0A00 \
    /D_WIN32_WINNT=0x0A00 \
    "${COMMON_INC[@]}" \
    /c "$SRC_DIR/third_party/sqlite/sqlite3.c" "/Fo:$SQLITE_OBJ"
fi

SOURCES=(
  pet_state.cpp
  storage.cpp
  updater.cpp
  model_downloader.cpp
  window_watcher.cpp
  clipboard_watcher.cpp
  npu_brain.cpp
  d2d_utils.cpp
  slime_window.cpp
  speech_bubble.cpp
  chat_panel.cpp
  dashboard_panel.cpp
  tray_icon.cpp
  main.cpp
)

OBJS=("$SQLITE_OBJ")
echo "==> Compiling 64-bit native Windows C++20 sources..."
for s in "${SOURCES[@]}"; do
  obj="$BUILD_DIR/${s%.cpp}.obj"
  echo "  [CXX] $s"
  clang-cl "${CXXFLAGS[@]}" /c "$SRC_DIR/src/$s" "/Fo:$obj"
  OBJS+=("$obj")
done

echo "==> Compiling Win32 resources (icon + UTF-8/PerMonitorV2 manifest)..."
llvm-rc /I "$XWIN/sdk/include/um" /I "$XWIN/sdk/include/shared" /FO "$BUILD_DIR/app.res" "$SRC_DIR/app.rc"
llvm-cvtres /MACHINE:X64 /OUT:"$BUILD_DIR/app.res.obj" "$BUILD_DIR/app.res"

echo "==> Linking 64-bit native Windows executable (硅宝.exe)..."
lld-link \
  /MACHINE:X64 \
  /SUBSYSTEM:WINDOWS \
  /ENTRY:wWinMainCRTStartup \
  /OPT:REF \
  /OPT:ICF \
  /LIBPATH:"$XWIN/crt/lib/x86_64" \
  /LIBPATH:"$XWIN/sdk/lib/ucrt/x86_64" \
  /LIBPATH:"$XWIN/sdk/lib/um/x86_64" \
  "${OBJS[@]}" \
  "$BUILD_DIR/app.res.obj" \
  user32.lib gdi32.lib d2d1.lib dwrite.lib dwmapi.lib shell32.lib ole32.lib advapi32.lib winhttp.lib \
  /OUT:"$BUILD_DIR/硅宝.exe"

ls -lh "$BUILD_DIR/硅宝.exe"
echo "==> Build succeeded!"
