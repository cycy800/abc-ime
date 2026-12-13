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
rem 2026-12-13: msys2 pacman 把 i686 包装到 C:\msys64\mingw32\mingw32\（root 下再套一层
rem mingw32\，i686-w64-mingw32-g++.exe 在 mingw32\mingw32\bin\），优先于旧的 C:\msys64\mingw32\bin。
if exist "C:\msys64\mingw32\mingw32\bin\i686-w64-mingw32-g++.exe" (set "TC32=C:\msys64\mingw32\mingw32" & goto :have32)
if exist "C:\msys64\mingw32\bin\i686-w64-mingw32-g++.exe" (set "TC32=C:\msys64\mingw32" & goto :have32)
if exist "C:\mingw32\bin\i686-w64-mingw32-g++.exe" (set "TC32=C:\mingw32" & goto :have32)
for /f "delims=" %%I in ('where i686-w64-mingw32-g++.exe 2^>nul') do (set "TC32=%%~dpI.." & goto :have32)
:have32
set "GXX=%TC32%\bin\i686-w64-mingw32-g++.exe"
set "LIBDIR=%TC32%\i686-w64-mingw32\lib"
rem windres 预处理经 popen 调同族 gcc（cc1），缺依赖 DLL 会 127 失败，需 bin\ 在 PATH 上
set "PATH=%TC32%\bin;%PATH%"
if not exist "%GXX%" goto :nogxx
set "WINDRES=%TC32%\bin\windres.exe"
rem 2026-12-13: 源码在 ..\src\（build\ 下已无 abc_tip.cpp）；windres 相对路径跨进程
rem cwd 不一致会找不到 rc，统一用 %CD% 拼绝对路径；LIBDIR 若缺 i686 库目录自动降级
rem （i686 gcc 自带默认搜索路径，-L 指向不存在目录 g++ 不报错，但保险起见先探测）。
set "SRCROOT=%CD%\..\src"
if not exist "%LIBDIR%" if exist "%TC32%\lib" set "LIBDIR=%TC32%\lib"
echo [1/2] Compiling version resource abc_ime.rc -> abc_ime32.res
if not exist "%WINDRES%" goto :nores
"%WINDRES%" --codepage=65001 "%SRCROOT%\abc_ime.rc" -O coff -o abc_ime32.res
if errorlevel 1 goto :failed
set "RESOBJ=abc_ime32.res"
goto :link
:nores
echo [WARN] windres.exe not found; DLL will have no VERSIONINFO
set "RESOBJ="
:link
echo [2/2] Compiling 32-bit abc_core + abc_tip + abc_settings -> abc_ime32.dll
"%GXX%" -std=c++17 -O2 -Wall -Wextra -finput-charset=UTF-8 -fexec-charset=UTF-8 -static -shared -I"%SRCROOT%" "%SRCROOT%\abc_core.cpp" "%SRCROOT%\abc_tip.cpp" "%SRCROOT%\abc_settings.cpp" %RESOBJ% "%SRCROOT%\abc_ime.def" -o abc_ime32.dll -L"%LIBDIR%" -luuid -lole32 -loleaut32 -ladvapi32 -luser32 -lgdi32 -lshell32 -lshlwapi -lcomdlg32
if errorlevel 1 goto :failed
echo [OK] %CD%\abc_ime32.dll
for %%F in (abc_ime32.dll) do echo      Size: %%~zF bytes
if not exist "%CD%\..\data\words.tsv" echo [WARN] data\words.tsv not found beside DLL; dictionary will be missing at runtime
endlocal
exit /b 0
:nogxx
echo [ERROR] 32-bit compiler not found.
echo         Set TC32 to your MinGW-w32 root, e.g.:
echo           set TC32=C:\msys64\mingw32\mingw32
echo         or place the toolchain in this folder as mingw32\mingw32\bin\i686-w64-mingw32-g++.exe
endlocal
exit /b 1
:failed
echo [ERROR] Build failed
endlocal
exit /b 1
