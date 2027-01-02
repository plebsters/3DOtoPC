@echo off
rem Make-Game-Installer.bat - drop a converted game's folder on this file to get a
rem Windows installer, a Setup .exe, for that one game, in an "installers" folder.
rem Needs Inno Setup 6, which is free: https://jrsoftware.org/isdl.php
setlocal EnableExtensions
title Make a game installer
set "CLI=%~dp03DO to PC CLI.exe"
if not exist "%CLI%" set "CLI=%~dp0dist\3DO to PC CLI.exe"
if not exist "%CLI%" goto :nocli
if "%~1"=="" goto :nogame
"%CLI%" installer "%~1"
if errorlevel 1 goto :end
start "" explorer "%~dp1..\installers"
goto :end

:nocli
echo "3DO to PC CLI.exe" was not found next to this file or in its dist folder.
goto :end

:nogame
echo Drop a converted game's folder, one of those in "games", on this file.

:end
echo.
pause
