@echo off
cd /d "%~dp0"

.\build\Release\tgbot.exe --routine dailies --debug
echo.
pause
