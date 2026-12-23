@echo off
chcp 65001 >nul
rem Запускаем консольный поиск. Запросы можно вводить построчно.
call "%~dp0..\Сборка\start.cmd" 13 cli
exit /b %errorlevel%
