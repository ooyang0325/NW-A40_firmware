@echo off
call "%~dp0run_custom_dsp.bat" --rollback %*
exit /b %errorlevel%
