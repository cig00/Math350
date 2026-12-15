@echo off
setlocal
set "PY_UV=%APPDATA%\uv\python\cpython-3.12-windows-x86_64-none\python.exe"
if exist "%PY_UV%" (
    "%PY_UV%" "%~dp0build.py" %*
) else (
    python "%~dp0build.py" %*
)
exit /b %ERRORLEVEL%
