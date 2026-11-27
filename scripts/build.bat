@echo off
rem Windows build: overlay via MSVC (cmake) + driver via WDK msbuild.
setlocal
cd /d %~dp0\..
where cmake >nul 2>nul || (echo cmake not found & exit /b 1)
cmake -S . -B build -A x64
cmake --build build --config Release
echo overlay built: build\Release\nzl_overlay.exe
echo driver: build driver.c with the WDK (see README) -> driver.sys
endlocal
