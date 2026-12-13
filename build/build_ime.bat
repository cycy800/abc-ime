@echo off
rem build_ime.bat - build x64 Smart ABC IME DLL (abc_ime.dll) with green MinGW-w64.
rem Compiles only. Does NOT register, install, or touch the registry.
rem Toolchain: shared green winlibs (x64). Override with env var TC64 if needed.
rem Sources live in this dir; at runtime data\ must sit beside the produced DLL.
setlocal
cd /d "%~dp0"

rem Default x64 toolchain: TC64 env var > project mingw64 > common installs > PATH.
if defined TC64 goto :have64
rem Prefer physical ASCII path: ld cannot open its own libs under non-ASCII paths.
if exist "%LOCALAPPDATA%\abc-build\mgw\bin\g++.exe" (set "TC64=%LOCALAPPDATA%\abc-build\mgw" & goto :have64)
if exist "%~dp0mingw64\bin\g++.exe" (set "TC64=%~dp0mingw64" & goto :have64)
if exist "C:\msys64\mingw64\bin\g++.exe" (set "TC64=C:\msys64\mingw64" & goto :have64)
if exist "C:\mingw64\bin\g++.exe" (set "TC64=C:\mingw64" & goto :have64)
for /f "delims=" %%I in ('where g++.exe 2^>nul') do (set "TC64=%%~dpI.." & goto :have64)
:have64
set "GXX=%TC64%\bin\g++.exe"
set "LIBDIR=%TC64%\x86_64-w64-mingw32\lib"
rem windres 预处理经 popen 调同族 gcc（cc1），缺依赖 DLL 会失败，需 bin\ 在 PATH 上
set "PATH=%TC64%\bin;%PATH%"
rem 2026-12-13: 源码在 ..\src\（build\ 下已无 abc_tip.cpp）；windres 相对路径跨进程
rem cwd 不一致会找不到 rc，统一用 %CD% 拼绝对路径。LIBDIR 在 msys2 布局下可能不存在
rem （库在 %TC64%\lib），gcc 自带默认搜索路径可兜底，存在性降级不影响链接。
set "SRCROOT=%CD%\..\src"
if not exist "%LIBDIR%" if exist "%TC64%\lib" set "LIBDIR=%TC64%\lib"

if not exist "%GXX%" goto :nogxx
set "WINDRES=%TC64%\bin\windres.exe"
echo [1/2] Compiling version resource abc_ime.rc -> abc_ime.res
if not exist "%WINDRES%" goto :nores
"%WINDRES%" --codepage=65001 "%SRCROOT%\abc_ime.rc" -O coff -o abc_ime.res
if errorlevel 1 goto :failed
set "RESOBJ=abc_ime.res"
goto :link
:nores
echo [WARN] windres.exe not found; DLL will have no VERSIONINFO
set "RESOBJ="
:link
echo [2/2] Compiling x64 abc_core + abc_tip + abc_settings -> abc_ime.dll
"%GXX%" -std=c++17 -O2 -Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8 -static -shared -I"%SRCROOT%" "%SRCROOT%\abc_core.cpp" "%SRCROOT%\abc_tip.cpp" "%SRCROOT%\abc_settings.cpp" %RESOBJ% "%SRCROOT%\abc_ime.def" -o abc_ime.dll -L"%LIBDIR%" -luuid -lole32 -loleaut32 -ladvapi32 -luser32 -lgdi32 -lshell32 -lshlwapi -lcomdlg32
if errorlevel 1 goto :failed
echo [OK] %CD%\abc_ime.dll
for %%F in (abc_ime.dll) do echo      Size: %%~zF bytes
if not exist "%CD%\..\data\words.tsv" echo [WARN] data\words.tsv not found beside DLL; dictionary will be missing at runtime
endlocal
exit /b 0
:nogxx
echo [ERROR] x64 compiler not found.
echo         Set TC64 to your MinGW-w64 x64 root, e.g.:
echo           set TC64=C:\msys64\mingw64
echo         or place the toolchain in this folder as mingw64\bin\g++.exe
endlocal
exit /b 1
:failed
echo [ERROR] Build failed
endlocal
exit /b 1
