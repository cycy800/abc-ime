@echo off
cd /d "%~dp0"
echo Running smart-ABC virtual desktop self test ...
rem Use python from PATH (no hardcoded per-machine user path).
set "PYTHON=python"
"%PYTHON%" "%CD%\selftest_gui.py" > "%CD%\selftest_run.log" 2>&1
echo EXIT=%ERRORLEVEL% >> "%CD%\selftest_run.log"
type "%CD%\selftest_run.log"
echo.
echo Report: %CD%\selftest_gui_result.txt
pause
