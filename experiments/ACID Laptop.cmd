@echo off
setlocal
cd /d "%~dp0.."
if not exist "build\sim-win\telaos_sim.exe" (
  echo Build the Windows simulator first. See docs\SIMULATOR.md
  pause
  exit /b 1
)
start "" "%CD%\build\sim-win\telaos_sim.exe" --audio --zoom 1 --open "%CD%\experiments\acid480\acid480.bax"
