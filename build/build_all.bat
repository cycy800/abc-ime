@echo off
rem build_all.bat - build both TIP DLLs in one shot (x64 + x86) for the NSIS installer.
rem Produces: abc_ime.dll  (64-bit, for 64-bit apps)  and abc_ime32.dll (32-bit, for WPS etc.)
rem data\ + skins\ + the two DLLs are everything the installer needs;
rem run `makensis installer.nsi` from this directory to build the exe.
setlocal
cd /d "%~dp0"
call build_ime.bat
if errorlevel 1 goto :fail
call build_ime32.bat
if errorlevel 1 goto :fail
rem perf 2026-12-09: build binary index (data\abc.idx) from TSVs.
rem Failure is non-fatal: runtime falls back to words.tsv, so do not goto :fail.
call tools\build_index.bat
if errorlevel 1 echo [WARN] build_index failed; runtime will use words.tsv fallback.
echo.
echo [ALL] Both DLLs built. NSIS inputs in place:
for %%F in (abc_ime.dll abc_ime32.dll data skins) do (
  if exist "%%F" (echo     [OK] %%F) else (echo     [MISSING] %%F)
)
if exist "data\abc.idx" (echo     [OK] data\abc.idx) else (echo     [MISSING] data\abc.idx - falls back to tsv)
endlocal
exit /b 0
:fail
echo [ERROR] A DLL build failed. See above.
endlocal
exit /b 1
