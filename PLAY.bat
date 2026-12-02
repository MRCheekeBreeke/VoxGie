@echo off
cd /d "%~dp0"
voxgie_game.exe %*
if errorlevel 1 pause
