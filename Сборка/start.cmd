@echo off
chcp 65001 >nul
setlocal
rem Используем UTF-8 для кириллицы в выводе программ и тестов.
set "PYTHONUTF8=1"
set "PYTHONIOENCODING=utf-8"
set "PYTHONDONTWRITEBYTECODE=1"

if defined IR_PYTHON goto configured
if exist "%~dp0..\.venv\Scripts\python.exe" (
  set "IR_PYTHON=%~dp0..\.venv\Scripts\python.exe"
  goto configured
)
where py >nul 2>nul
if errorlevel 1 goto frompath
py -3 -B -X utf8 "%~dp0run.py" %*
goto done

:frompath
python -B -X utf8 "%~dp0run.py" %*
goto done

:configured
"%IR_PYTHON%" -B -X utf8 "%~dp0run.py" %*

:done
rem Передаём код завершения программы. При двойном щелчке оставляем окно открытым.
set "result=%errorlevel%"
if not defined IR_NO_PAUSE pause
exit /b %result%
