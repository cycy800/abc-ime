@echo off
rem run_vtests.bat - compile and run all 27 verify tests (x64 mingw64).
rem No register / no install / no registry touch. Outputs _vtest\out_*.txt + fail_summary.txt
setlocal
cd /d "%~dp0"
if not exist "C:/msys64/mingw64/bin/g++.exe" (
  echo [ERROR] mingw64 gpp not found
  exit /b 1
)
set "PATH=C:/msys64/mingw64/bin;%PATH%"
set "GXX=C:/msys64/mingw64/bin/g++.exe"
if not exist _vtest mkdir _vtest
del /q _vtest\out_*.txt _vtest\fail_summary.txt 2>nul

for %%A in (abbr ax cand caps combo ctrlcombo dad_text features final group index lazy lex logic longest mixed mixed2 mixed3 more news polyphone purestroke remaining rules seg sentence shuangpin) do (
  call :compile_run "%%A"
  if errorlevel 1 (echo [BUILD FAIL] %%A & exit /b 1)
)

echo ===== FAIL distribution =====
type _vtest\fail_summary.txt 2>nul
exit /b 0

:compile_run
set "n=%~1"
set "EXTRA="
if /i "%n%"=="lazy" set "EXTRA=-lole32 _vtest\libmsctf.a"
if not exist "verify_%n%.cpp" (echo MISSING verify_%n%.cpp & exit /b 1)
"%GXX%" -std=c++17 -O2 -finput-charset=UTF-8 -fexec-charset=UTF-8 -I.. -I..\src ..\src\abc_core.cpp "verify_%n%.cpp" -o "_vtest\%n%.exe" -static -lkernel32 -luser32 %EXTRA%
if errorlevel 1 (echo COMPILE_FAIL %n% & exit /b 1)
echo COMPILE_OK %n%
_vtest\%n%.exe > _vtest\out_%n%.txt 2>&1
echo RUN %n% exit=%ERRORLEVEL%
findstr /r /c:"FAIL" _vtest\out_%n%.txt >> _vtest\fail_summary.txt 2>nul
exit /b 0
