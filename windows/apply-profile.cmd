@echo off
rem Drag a .ocp profile onto this file (or run: apply-profile.cmd my.ocp).
rem Installs OneCurve so the curve is re-applied at boot, logon, unlock and
rem mouse plug-in, then applies it now. Needs administrator rights once.
setlocal
if "%~1"=="" (
  echo Drag a .ocp profile onto this file.
  pause
  exit /b 2
)
net session >nul 2>&1
if errorlevel 1 (
  powershell -NoProfile -Command "Start-Process -Verb RunAs -FilePath '%~f0' -ArgumentList '\"%~f1\"'" 2>nul || (
    echo Right-click this file and choose "Run as administrator".
    pause
  )
  exit /b
)
"%~dp0onecurve.exe" install "%~f1"
echo.
"%~dp0onecurve.exe" status
pause
