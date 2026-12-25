@echo off
title Aegis Engine - Launcher
cd /d "%~dp0"

if exist "bin\godot.windows.editor.x86_64.exe" (
    start "" "bin\godot.windows.editor.x86_64.exe"
) else (
    echo [ERROR] Executable not found! Run build_aegis.bat first.
    pause
)
