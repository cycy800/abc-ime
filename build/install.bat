@echo off
rem =====================================================================
rem  仅限虚拟机验证，禁止在工作机执行（红线 9）
rem  本脚本从不自动执行；涉及注册表与系统目录，须先在隔离虚拟机验证。
rem  编码约定：CMD 按 GBK 解析 UTF-8 中文会破坏引号配对，故中文只出现在
rem  rem 注释行，以下全部可执行行、提示与标签一律 ASCII。
rem  注册两个架构：64 位应用加载 abc_ime.dll，32 位应用加载 abc_ime32.dll。
rem =====================================================================
setlocal
cd /d "%~dp0"

rem --- 1. administrator check: net session fails without elevation ---
net session >nul 2>&1
if errorlevel 1 (
  echo [ERROR] Administrator privileges required.
  echo         Right-click install.bat and choose Run as administrator.
  echo         Aborted. Nothing was registered.
  pause
  exit /b 1
)

rem --- 2. both DLLs must exist before anything touches the registry ---
if not exist "%CD%\abc_ime.dll" (
  echo [ERROR] Missing abc_ime.dll in the script folder.
  echo         Build it with build_ime.bat or Makefile.ime first. Aborted.
  pause
  exit /b 1
)
if not exist "%CD%\abc_ime32.dll" (
  echo [ERROR] Missing abc_ime32.dll in the script folder.
  echo         Build it with build_ime32.bat first. Aborted.
  pause
  exit /b 1
)

rem --- 2.5 perf 2026-12-09: verify binary index deployment (missing -> tsv fallback) ---
if exist "%CD%\data\abc.idx" (
  echo [OK] data\abc.idx present. Binary index path enabled.
) else (
  echo [WARN] data\abc.idx MISSING. Runtime will fall back to words.tsv ~4s load.
  echo         Run tools\build_index.bat to generate it, then re-run install.
)

rem --- 2.6 perf 2026-12-09: force settings.ini debugLog=0 (logging baseline) ---
rem     Settings window toggle is preserved; this only resets the deployed default.
powershell -NoProfile -Command "$sig='[DllImport(''kernel32.dll'',CharSet=CharSet.Unicode)]public static extern bool WritePrivateProfileString(string s,string k,string v,string f);';$t=Add-Type -MemberDefinition $sig -Name Ini -Namespace W -PassThru;$ini=Join-Path $env:APPDATA 'AbcIme\settings.ini';if(Test-Path $ini){[void][W.Ini]::WritePrivateProfileString('settings','debugLog','0',$ini);Write-Host '[OK] settings.ini debugLog=0'}else{Write-Host '[INFO] settings.ini not created yet; default debugLog=false applies'}"

rem --- 3. detect 64-bit registrar ---
rem Sysnative is visible to 32-bit processes only; a 64-bit CMD from Explorer
rem must use System32 (which is the 64-bit system dir in that view).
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

rem --- 4. register 64-bit; stop immediately on any failure ---
echo [1/2] Registering abc_ime.dll 64-bit ...
"%REGSVR64%" /s "%CD%\abc_ime.dll"
if errorlevel 1 (
  echo [ERROR] regsvr32 failed for abc_ime.dll 64-bit. Stopped.
  echo         Run uninstall.bat to roll back, then retry.
  pause
  exit /b 1
)

rem --- 5. register 32-bit; stop immediately on any failure ---
echo [2/2] Registering abc_ime32.dll 32-bit ...
"%WINDIR%\SysWOW64\regsvr32.exe" /s "%CD%\abc_ime32.dll"
if errorlevel 1 (
  echo [ERROR] regsvr32 failed for abc_ime32.dll 32-bit. Stopped.
  echo         Run uninstall.bat to roll back, then retry.
  pause
  exit /b 1
)

echo [OK] Both architectures registered. Re-login may be required.
pause
endlocal
exit /b 0
