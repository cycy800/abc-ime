@echo off
rem build_ime32.bat - build x86 (32-bit) Smart ABC IME DLL (abc_ime32.dll).
rem 32-bit apps (WPS 32-bit, some Office) can only load a 32-bit TIP DLL.
rem Compiles only. Does NOT register, install, or touch the registry.
rem Toolchain: shared green mingw32 (i686). Override with env var TC32 if needed.
setlocal
cd /d "%~dp0"

rem Default 32-bit toolchain: TC32 env var > project mingw32\mingw32 > common installs > PATH.
if defined TC32 goto :have32
rem Prefer physical ASCII path: ld cannot open its own libs under non-ASCII paths.
if exist "%LOCALAPPDATA%\abc-build\mgw32\bin\i686-w64-mingw32-g++.exe" (set "TC32=%LOCALAPPDATA%\abc-build\mgw32" & goto :have32)
if exist "%~dp0mingw32\mingw32\bin\i686-w64-mingw32-g++.exe" (set "TC32=%~dp0mingw32\mingw32" & goto :have32)
if exist "C:\msys64\mingw32\bin\i686-w64-mingw32-g++.exe" (set "TC32=C:\msys64\mingw32" & goto :have32)
if exist "C:\mingw32\bin\i686-w64-mingw32-g++.exe" (set "TC32=C:\mingw32" & goto :have32)
for /f "delims=" %%I in ('where i686-w64-mingw32-g++.exe 2^>nul') do (set "TC32=%%~dpI.." & goto :have32)
:have32
set "GXX=%TC32%\bin\i686-w64-mingw32-g++.exe"
set "LIBDIR=%TC32%\i686-w64-mingw32\lib"

if not exist "%GXX%" goto :nogxx
set "WINDRES=%TC32%\bin\windres.exe"
echo [1/2] Compiling version resource abc_ime.rc -> abc_ime32.res
if not exist "%WINDRES%" goto :nores
"%WINDRES%" --codepage=65001 abc_ime.rc -O coff -o abc_ime32.res
if errorlevel 1 goto :failed
set "RESOBJ=abc_ime32.res"
goto :link
:nores
echo [WARN] windres.exe not found; DLL will have no VERSIONINFO
set "RESOBJ="
:link
echo [2/2] Compiling 32-bit abc_core + abc_tip + abc_settings -> abc_ime32.dll
"%GXX%" -std=c++17 -O2 -Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8 -static -shared -I. abc_core.cpp abc_tip.cpp abc_settings.cpp %RESOBJ% abc_ime.def -o abc_ime32.dll -L"%LIBDIR%" -luuid -lole32 -loleaut32 -ladvapi32 -luser32 -lgdi32 -lshell32 -lshlwapi -lcomdlg32
if errorlevel 1 goto :failed
echo [OK] %CD%\abc_ime32.dll
for %%F in (abc_ime32.dll) do echo      Size: %%~zF bytes
endlocal
exit /b 0
:nogxx
echo [ERROR] 32-bit compiler not found.
echo         Set TC32 to your MinGW-w32 root, e.g.:
echo           set TC32=C:\msys64\mingw32
echo         or place the toolchain in this folder as mingw32\mingw32\bin\i686-w64-mingw32-g++.exe
endlocal
exit /b 1
:failed
echo [ERROR] Build failed
endlocal
exit /b 1
