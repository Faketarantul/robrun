#!/bin/bash
# Linux build + tests (portable core) + optional Windows cross-check.
set -e
cd "$(dirname "$0")/.."
CXX=${CXX:-g++}
CXXFLAGS="-std=c++17 -Wall -Wextra -Iinclude"
mkdir -p build
$CXX $CXXFLAGS -c src/common/math3d.cpp -o build/math3d.o
$CXX $CXXFLAGS -c src/common/settings.cpp -o build/settings.o
$CXX $CXXFLAGS tests/test_math3d.cpp build/math3d.o build/settings.o -o build/test_math3d
$CXX $CXXFLAGS tests/test_settings.cpp build/math3d.o build/settings.o -o build/test_settings
./build/test_math3d
./build/test_settings

# Optional: cross-compile the Windows overlay and syntax-check the kernel
# driver when the `ziglang` pip package is available (zig cc with the
# mingw target; provides windows.h + ddk/ntddk.h). This catches Win32
# build breaks from Linux.
if python3 -c "import ziglang" >/dev/null 2>&1; then
  python3 -m ziglang c++ -target x86_64-windows-gnu -std=c++17 -Wall -Wextra -Iinclude \
    src/overlay/main.cpp src/overlay/memory.cpp src/overlay/menu.cpp \
    src/common/math3d.cpp src/common/settings.cpp \
    -o build/nzl_overlay.exe -lgdi32 -luser32 -ladvapi32 -lwinmm
  WDKH=$(python3 -c "import ziglang,os;print(os.path.join(os.path.dirname(ziglang.__file__),'lib','libc','include','any-windows-any','ddk'))")
  python3 -m ziglang cc -target x86_64-windows-gnu -c -Wall -I"$WDKH" \
    src/driver/driver.c -o build/driver_check.obj
  echo "windows cross-check OK (build/nzl_overlay.exe + build/driver_check.obj)"
else
  echo "ziglang not installed - windows cross-check skipped (pip install ziglang)"
fi

echo "build.sh OK (exit 0)"
