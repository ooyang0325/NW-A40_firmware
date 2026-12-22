@echo off
call "%~dp0run_custom_dsp.bat" --status %*
exit /b %errorlevel%
