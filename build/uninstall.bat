@echo off
rem =====================================================================
rem  仅限虚拟机验证，禁止在工作机执行（红线 9）
rem  本脚本从不自动执行；仅在隔离虚拟机中用于回滚 install.bat 的注册。
rem  编码约定：CMD 按 GBK 解析 UTF-8 中文会破坏引号配对，故中文只出现在
rem  rem 注释行，以下全部可执行行、提示与标签一律 ASCII。
rem =====================================================================
setlocal
cd /d "%~dp0"

rem --- 1. administrator check: net session fails without elevation ---
net session >nul 2>&1
if errorlevel 1 (
  echo [ERROR] Administrator privileges required.
  echo         Aborted. Nothing was unregistered.
  pause
  exit /b 1
)

rem --- 2. detect 64-bit registrar (Sysnative is 32-bit-process-only) ---
set "REGSVR64=%WINDIR%\System32\regsvr32.exe"
if exist "%WINDIR%\Sysnative\regsvr32.exe" set "REGSVR64=%WINDIR%\Sysnative\regsvr32.exe"

if not exist "%REGSVR64%" (
  echo [ERROR] 64-bit regsvr32 not found. Aborted.
  pause
  exit /b 1
)
if not exist "%WINDIR%\SysWOW64\regsvr32.exe" (
  echo [ERROR] 32-bit regsvr32 not found in SysWOW64. Aborted.
  pause
  exit /b 1
)

rem --- 3. unregister 64-bit; stop immediately on any failure ---
echo [1/2] Unregistering abc_ime.dll 64-bit ...
"%REGSVR64%" /u /s "%CD%\abc_ime.dll"
if errorlevel 1 (
  echo [ERROR] regsvr32 /u failed for abc_ime.dll 64-bit. Stopped.
  echo         Check whether the DLL is still loaded by a host process.
  pause
  exit /b 1
)

rem --- 4. unregister 32-bit; stop immediately on any failure ---
echo [2/2] Unregistering abc_ime32.dll 32-bit ...
"%WINDIR%\SysWOW64\regsvr32.exe" /u /s "%CD%\abc_ime32.dll"
if errorlevel 1 (
  echo [ERROR] regsvr32 /u failed for abc_ime32.dll 32-bit. Stopped.
  echo         Check whether the DLL is still loaded by a host process.
  pause
  exit /b 1
)

echo [OK] Both architectures unregistered. Re-login may be required.
pause
endlocal
exit /b 0
