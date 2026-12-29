@echo off
setlocal
set "sim=%~dp0telaos_sim.exe"
set "demo=%~dp0examples\webview\webview.bax"
if not exist "%demo%" (
    set "sim=%~dp0..\..\build\sim-win\telaos_sim.exe"
    set "demo=%~dp0webview\webview.bax"
)
if not exist "%sim%" (
    echo Build the TelaOS simulator in build\sim-win first.
    pause
    exit /b 1
)
start "" "%sim%" --ephemeral --open "%demo%"
