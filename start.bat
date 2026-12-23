@echo off
chcp 65001 >nul
cd /d "%~dp0"
set "PY=py -3"
where py >nul 2>nul || set "PY=python"
%PY% -c "import sys; sys.exit(sys.version_info < (3, 10))" 2>nul
if errorlevel 1 (
  echo Python 3.10 or newer is needed: https://www.python.org/downloads/
  pause
  exit /b 1
)
%PY% -c "import numpy" 2>nul
if errorlevel 1 (
  echo numpy is needed for the SNN music.
  choice /c YN /m "Install numpy now with pip"
  if errorlevel 2 (echo Without numpy the built-in song table plays.) else %PY% -m pip install numpy
)
%PY% -B app\main.py %*
if errorlevel 1 pause
