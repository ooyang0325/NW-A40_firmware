@echo off
setlocal
chcp 65001 >nul
"%~dp0app\python\python.exe" -B "%~dp0app\tools\firmware_analysis\m2_integration\oneclick_installer.py" %*
exit /b %errorlevel%
