@echo off
chcp 65001 >nul
rem Запускаем панель, в которой видна очередь загрузки документов.
call "%~dp0..\Сборка\start.cmd" 2 queue
exit /b %errorlevel%
