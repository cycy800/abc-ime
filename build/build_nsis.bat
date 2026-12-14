@echo off
rem build_nsis.bat - package the NSIS installer (package only; no register/install/registry).
rem NSIS resolves File directives relative to the script's own directory, so we stage
rem inputs (2 DLLs + data + skins + a local nsi copy) inside build\, then patch the
rem local copy's OutFile line to an ASCII absolute path into ..\dist\ and run makensis.
rem Usage: build\build_nsis.bat
setlocal
cd /d "%~dp0"

if not exist "D:\WB-Portable\workspace\Claw\2026-11-13-17-09-28\toolchain\nsis\nsis-3.10\Bin\makensis.exe" (
  echo [ERROR] makensis not found
  exit /b 1
)
set "MAKENSIS=D:\WB-Portable\workspace\Claw\2026-11-13-17-09-28\toolchain\nsis\nsis-3.10\Bin\makensis.exe"

rem Stage NSIS inputs in build\ (the two DLLs are already here from build_ime*.bat)
if not exist data mkdir data
copy /y "..\data\*" "data\" >nul
if not exist skins mkdir skins
copy /y "..\skins\*" "skins\" >nul
copy /y "..\installer\installer.nsi" "installer_local.nsi" >nul

rem Patch the local nsi copy's OutFile to an ASCII absolute path into dist
python "_patch_nsi.py"
if errorlevel 1 (echo [ERROR] _patch_nsi.py failed & goto :clean)

"%MAKENSIS%" -V3 "installer_local.nsi"
if errorlevel 1 (echo [ERROR] makensis failed & goto :clean)
echo [OK] ..\dist\abc-ime-installer-v2.0.3.exe

:clean
rem Remove the staged inputs we created (leave the two DLLs; they belong to the build)
del /q "data\*" 2>nul
rmdir "data" 2>nul
del /q "skins\*" 2>nul
rmdir "skins" 2>nul
del /q "installer_local.nsi" 2>nul
exit /b 0
