@echo off
chcp 65001 >nul
rem Показываем, на каких узлах MongoDB хранится весь корпус, и читаем пример статьи.
call "%~dp0..\Сборка\start.cmd" 2 corpus
exit /b %errorlevel%
