@echo off
rem Removes the virtual camera from Windows.
cd /d "%~dp0"
softcam_installer.exe unregister "%~dp0softcam.dll"
pause
