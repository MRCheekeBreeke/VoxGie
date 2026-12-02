@echo off
cd /d "%~dp0"
voxgie_server.exe
if errorlevel 1 pause
