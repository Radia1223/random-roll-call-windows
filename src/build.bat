@echo off
chcp 65001 >nul
title Build chouxuehao-float
setlocal

set "PY="
if not defined PY for /f "delims=" %%i in ('where py 2^>nul') do if not defined PY set "PY=%%i"
if not defined PY for /f "delims=" %%i in ('where python 2^>nul') do if not defined PY set "PY=%%i"
if not defined PY if exist "%LOCALAPPDATA%\Programs\Python\python.exe" set "PY=%LOCALAPPDATA%\Programs\Python\python.exe"

if not defined PY (
  echo [ERROR] Python not found. Install Python or edit this .bat.
  pause
  exit /b 1
)

set PYTHONUTF8=1
set PYTHONIOENCODING=utf-8

"%PY%" "%~dp0build.py"
echo.
pause
