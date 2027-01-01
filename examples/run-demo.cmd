@echo off
setlocal
rem Initialize the showcase once and retain its layout in the user profile.
if not defined LOCALAPPDATA goto :failed
if not exist "%~dp0VERSION" goto :failed
set /p DW_DEMO_VERSION=<"%~dp0VERSION"
set "DW_DEMO_DIR=%LOCALAPPDATA%\DesktopWidgetComponentDemo-%DW_DEMO_VERSION%"
set "DW_DEMO_CONFIG=%DW_DEMO_DIR%\config"

if not exist "%~dp0panebloom.exe" goto :failed
if not exist "%DW_DEMO_CONFIG%\." (
    mkdir "%DW_DEMO_CONFIG%" || goto :failed
)
if not exist "%DW_DEMO_CONFIG%\widget.json" (
    if not exist "%DW_DEMO_DIR%\content\." (
        mkdir "%DW_DEMO_DIR%\content" || goto :failed
    )
    if not exist "%DW_DEMO_DIR%\content\content.json" (
        copy "%~dp0examples\demo-content.json" "%DW_DEMO_DIR%\content\content.json" >nul || goto :failed
    )
    copy "%~dp0examples\demo-widgets.json" "%DW_DEMO_CONFIG%\widget.json" >nul || goto :failed
)
if not exist "%DW_DEMO_CONFIG%\theme.json" (
    copy "%~dp0config\theme.json" "%DW_DEMO_CONFIG%\theme.json" >nul || goto :failed
)
start "" "%~dp0panebloom.exe" --config "%DW_DEMO_CONFIG%" --data-dir "%DW_DEMO_DIR%" --schemas "%~dp0schemas"
if errorlevel 1 goto :failed
exit /b 0

:failed
echo Could not open the Desktop Widget showcase. Run this launcher from the extracted package.
pause
exit /b 1
