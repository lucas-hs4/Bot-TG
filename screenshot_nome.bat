@echo off
cd /d "%~dp0"

set "NOME=assistente1"

if not exist "debug" mkdir "debug"
echo Salvando screenshot em "debug\%NOME%.png"...
.\build\Release\tgbot.exe --screenshot "debug\%NOME%.png"
echo.
