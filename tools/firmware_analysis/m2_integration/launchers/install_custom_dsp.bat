@echo off
call "%~dp0run_custom_dsp.bat" --install %*
exit /b %errorlevel%
