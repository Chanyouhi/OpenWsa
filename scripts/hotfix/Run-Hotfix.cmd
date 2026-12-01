@echo off
title OpenWsa v2.3.0 Hotfix Patch 1
net session >nul 2>&1
if %errorlevel% neq 0 (
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Fix-OpenWsa-Startup.ps1"
echo.
pause
