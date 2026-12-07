@echo off
title BF6 Director
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\bf6.ps1" play %*
echo.
pause
