@echo off
setlocal
set "deploy=%~dp0..\deploy_m2_adb.py"
set "local_adb=%~dp0..\..\..\platform-tools\adb.exe"
set "rc=1"

if "%~1"=="" (
    echo Use install_custom_dsp.bat, rollback_custom_dsp.bat, or status_custom_dsp.bat.
    goto finish
)
if not exist "%deploy%" (
    echo Installer files are missing. Extract the entire ZIP before running a launcher.
    goto finish
)
py -3 -c "import sys; sys.exit(sys.version_info.__lt__((3, 8)))" >nul 2>nul
if not errorlevel 1 (
    set "python=py -3"
) else (
    python -c "import sys; sys.exit(sys.version_info.__lt__((3, 8)))" >nul 2>nul
    if errorlevel 1 (
        echo Python 3.8 or newer is required. Install Python and enable the launcher or add Python to PATH.
        goto finish
    )
    set "python=python"
)
if exist "%local_adb%" (
    "%local_adb%" version >nul 2>nul
) else (
    adb version >nul 2>nul
)
if errorlevel 1 (
    echo ADB is required. Install Android SDK Platform-Tools separately and add its folder to PATH.
    goto finish
)
echo Connect the supported NW-A40 in ADB mode. If multiple devices are connected, use --serial.
%python% "%deploy%" %*
set "rc=%errorlevel%"
if "%rc%"=="0" (
    echo Completed. After a successful install or rollback, reboot the Walkman to apply changes.
) else (
    echo Operation failed. Review the error above. Run status_custom_dsp.bat to inspect the device before retrying.
)

:finish
pause
exit /b %rc%
