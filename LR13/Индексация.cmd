@echo off
chcp 65001 >nul
rem Строим индекс на всём корпусе документов из LR1.
call "%~dp0..\Сборка\start.cmd" 13 index
exit /b %errorlevel%
