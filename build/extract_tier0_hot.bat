@echo off
rem extract_tier0_hot.bat - compile & run the Tier0 hot-file extractor (2026-12-10 round 2).
rem Produces: data\tier0_hot.tsv  (words w>=wordMin + sentences w>=sentMin, ~1.6MB @ 5000/5000).
rem Runtime load() prefers this small file to build the Tier0 index in tens of ms;
rem full words/sentences.tsv is parsed in the background for the 0-diff cold fill.
rem Runs in FOREGROUND CMD on dad's machine; explicit toolchain TC64.
setlocal
cd /d "%~dp0"

rem Resolve toolchain: env TC64 > msys64 > mingw64 > PATH.
if defined TC64 goto :have64
if exist "C:\msys64\mingw64\bin\g++.exe" (set "TC64=C:\msys64\mingw64" & goto :have64)
if exist "C:\mingw64\bin\g++.exe"        (set "TC64=C:\mingw64" & goto :have64)
for /f "delims=" %%I in ('where g++.exe 2^>nul') do (set "TC64=%%~dpI.." & goto :have64)
echo [ERROR] g++.exe not found. Set TC64=C:\msys64\mingw64
endlocal
exit /b 1
:have64
set "GXX=%TC64%\bin\g++.exe"

rem Default thresholds = A 档 5000/5000. Override via env for 紧/宽 档.
set "WMIN=5000"
set "SMIN=5000"
if not "%~1"=="" set "WMIN=%~1"
if not "%~2"=="" set "SMIN=%~2"

echo [1/2] Compiling extract_tier0_hot.exe ...
"%GXX%" -std=c++17 -O2 -Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8 -static extract_tier0_hot.cpp -o extract_tier0_hot.exe
if errorlevel 1 (
  echo [ERROR] Compile failed.
  endlocal
  exit /b 1
)

echo [2/2] Running extract_tier0_hot.exe (data dir = ..\data, thresholds %WMIN%/%SMIN%) ...
extract_tier0_hot.exe --data ..\data --wordmin %WMIN% --sentmin %SMIN%
if errorlevel 1 (
  echo [ERROR] extract_tier0_hot.exe failed.
  endlocal
  exit /b 1
)

if exist "..\data\tier0_hot.tsv" (
  echo [OK] ..\data\tier0_hot.tsv generated.
  for %%F in ("..\data\tier0_hot.tsv") do echo      Size: %%~zF bytes
) else (
  echo [ERROR] ..\data\tier0_hot.tsv not found after build.
  endlocal
  exit /b 1
)
endlocal
exit /b 0
