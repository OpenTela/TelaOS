@echo off
setlocal
set "sim=%~dp0telaos_sim.exe"
if not exist "%sim%" set "sim=%~dp0..\..\build\sim-win\telaos_sim.exe"
if not exist "%sim%" (
    echo Build the TelaOS simulator in build\sim-win first.
    pause
    exit /b 1
)
for %%f in ("%sim%") do set "web=%%~dpfdata\apps\web\web.bax"
start "" "%sim%" --open "%web%"
