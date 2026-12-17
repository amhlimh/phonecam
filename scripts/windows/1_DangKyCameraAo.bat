@echo off
rem Registers the PhoneCam virtual camera (needs admin, Windows will ask).
cd /d "%~dp0"
softcam_installer.exe register "%~dp0softcam.dll"
pause
