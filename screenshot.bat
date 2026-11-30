@echo off
cd /d "%~dp0"

if not exist "debug" mkdir "debug"

set "OUT=debug\tela.png"
if not exist "%OUT%" goto :capture

set /a N=1
:loop
set "OUT=debug\tela(%N%).png"
if exist "%OUT%" (
    set /a N+=1
    goto :loop
)

:capture
echo Salvando screenshot em "%OUT%"...
.\build\Release\tgbot.exe --screenshot "%OUT%"
echo.
pause
