@echo off
rem Make-Comparison.bat - a side-by-side video of a converted game and the same
rem disc on the 3DO (the Opera emulator), lined up on gameplay.
rem First time: run tools\reference\Setup-Reference.ps1 (this asks to run it if needed).
setlocal
set "HERE=%~dp0"
if not exist "%HERE%tools\reference\ref_runner.exe" (
  echo The comparison tools are not set up yet. Setting them up now...
  powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%tools\reference\Setup-Reference.ps1" || goto :fail
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%HERE%tools\reference\Make-Comparison.ps1" %* || goto :fail
pause
exit /b 0
:fail
echo.
echo Something went wrong; see the messages above.
pause
exit /b 1
