@echo off
rem build_index.bat - compile & run the abc.idx builder (2026-12-09 perf change 4A).
rem Produces: data\abc.idx  (binary index, 7 source fingerprints).
rem Runs in FOREGROUND CMD on dad's machine; explicit toolchain TC64.
setlocal
cd /d "%~dp0"

rem Resolve toolchain: env TC64 > msys64 > mingw64 > PATH.
if defined TC64 goto :have64
if exist "C:\msys64\mingw64\bin\g++.exe" (set "TC64=C:\msys64\mingw64" & goto :have64)
if exist "C:\mingw64\bin\g++.exe" (set "TC64=C:\mingw64" & goto :have64)
for /f "delims=" %%I in ('where g++.exe 2^>nul') do (set "TC64=%%~dpI.." & goto :have64)
echo [ERROR] g++.exe not found. Set TC64=C:\msys64\mingw64
endlocal
exit /b 1
:have64
set "GXX=%TC64%\bin\g++.exe"

echo [1/2] Compiling build_index.exe ...
"%GXX%" -std=c++17 -O2 -Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8 -I.. ..\abc_core.cpp build_index.cpp -o build_index.exe
if errorlevel 1 (
  echo [ERROR] Compile failed.
  endlocal
  exit /b 1
)

echo [2/2] Running build_index.exe (data dir = ..\data) ...
build_index.exe
if errorlevel 1 (
  echo [ERROR] build_index.exe failed.
  endlocal
  exit /b 1
)

if exist "..\data\abc.idx" (
  echo [OK] ..\data\abc.idx generated.
  for %%F in ("..\data\abc.idx") do echo      Size: %%~zF bytes
) else (
  echo [ERROR] ..\data\abc.idx not found after build.
  endlocal
  exit /b 1
)
endlocal
exit /b 0
