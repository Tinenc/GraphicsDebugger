@echo off
setlocal EnableExtensions
title TinecmaTool (DF + Bread) - Capture Control Center

cd /d "%~dp0"
set "TOOLS_DIR=%~dp0"
if "%TOOLS_DIR:~-1%"=="\" set "TOOLS_DIR=%TOOLS_DIR:~0,-1%"
set "GUI_SCRIPT=%TOOLS_DIR%\df_launcher_gui.ps1"

rem Request Administrator privileges (required by official DF/WeGame capture flow)
net session >nul 2>&1
if %errorlevel% neq 0 (
    powershell -NoProfile -Command "Start-Process -FilePath 'powershell.exe' -ArgumentList @('-NoProfile','-ExecutionPolicy','Bypass','-WindowStyle','Hidden','-File',('\"' + $env:GUI_SCRIPT + '\"')) -WorkingDirectory $env:TOOLS_DIR -Verb RunAs"
    exit /b 0
)

start "" /b powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "%GUI_SCRIPT%"
exit /b 0
