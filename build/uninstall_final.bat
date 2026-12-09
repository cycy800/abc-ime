@echo off
setlocal
rem =====================================================================
rem  FINAL cleanup of OLD SmartABC IME registration (2026-12-07).
rem  Unregisters CLSID {6C1F3A20-9E4B-4D71-8A55-2B7D0E1C4F90} in both
rem  architectures and removes leftover CTF/TIP keys, so a clean reboot
rem  can re-install deploy10 fresh.
rem  Encoding: all executable lines are ASCII (GBK-safe).
rem =====================================================================
cd /d "%~dp0"

rem --- 1. administrator check ---
net session >nul 2>&1
if errorlevel 1 (
  echo [ERROR] Administrator privileges required.
  echo         Right-click this file and choose Run as administrator.
  echo         Aborted. Nothing was unregistered.
  pause
  exit /b 1
)

rem --- 2. locate 64-bit registrar (Sysnative only exists for 32-bit processes) ---
set "REGSVR64=%WINDIR%\System32\regsvr32.exe"
if exist "%WINDIR%\Sysnative\regsvr32.exe" set "REGSVR64=%WINDIR%\Sysnative\regsvr32.exe"

set "D10=%CD%\deploy10"

echo [1/4] Unregister abc_ime.dll 64-bit ...
if exist "%D10%\abc_ime.dll" "%REGSVR64%" /u /s "%D10%\abc_ime.dll"

echo [2/4] Unregister abc_ime32.dll 32-bit ...
if exist "%D10%\abc_ime32.dll" "%WINDIR%\SysWOW64\regsvr32.exe" /u /s "%D10%\abc_ime32.dll"

echo [3/4] Remove leftover CLSID keys (HKCR + Wow6432Node) ...
reg delete "HKCR\CLSID\{6C1F3A20-9E4B-4D71-8A55-2B7D0E1C4F90}" /f >nul 2>&1
reg delete "HKLM\SOFTWARE\WOW6432Node\Classes\CLSID\{6C1F3A20-9E4B-4D71-8A55-2B7D0E1C4F90}" /f >nul 2>&1

echo [4/4] Remove leftover CTF/TIP keys ...
reg delete "HKLM\SOFTWARE\Microsoft\CTF\TIP\{6C1F3A20-9E4B-4D71-8A55-2B7D0E1C4F90}" /f >nul 2>&1
reg delete "HKCU\SOFTWARE\Microsoft\CTF\TIP\{6C1F3A20-9E4B-4D71-8A55-2B7D0E1C4F90}" /f >nul 2>&1

echo [OK] Old SmartABC IME registration removed.
echo      Now reboot the PC, then run deploy10\install_deploy10.bat
echo      as administrator to install the fixed version.
pause
endlocal
exit /b 0
