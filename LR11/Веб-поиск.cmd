@echo off
chcp 65001 >nul
rem Открываем форму поиска для этой ЛР в браузере.
call "%~dp0..\Сборка\start.cmd" 11 web
exit /b %errorlevel%
