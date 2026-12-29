@echo off
setlocal
cd /d "%~dp0.."
set "port=%~1"
if not defined port set "port=COM3"
set "pythonexe=%USERPROFILE%\.platformio\penv\Scripts\python.exe"
if not exist "%pythonexe%" set "pythonexe=python"
"%pythonexe%" -B tools\pcm_monitor.py "%port%"
if errorlevel 1 pause
