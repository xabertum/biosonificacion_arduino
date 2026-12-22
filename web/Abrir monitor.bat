@echo off
rem Abre el monitor de la planta con los botones de carga
title Monitor de la planta
chcp 65001 >nul
set PYTHONUTF8=1
cd /d "%~dp0"
set "PY=python"
where py >nul 2>nul
if not errorlevel 1 set "PY=py"
%PY% cargador.py %*
if errorlevel 1 pause
