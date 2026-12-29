@echo off
setlocal
set "dir=%~dp0"
if not exist "%dir%telaos_sim.exe" set "dir=%~dp0..\..\build\sim-win\"
set "sim=%dir%telaos_sim.exe"
if not exist "%sim%" (
    echo Build the TelaOS simulator in build\sim-win first.
    pause
    exit /b 1
)
set "web=%dir%data\apps\web\web.bax"
start "" "%sim%" --open "%web%"
