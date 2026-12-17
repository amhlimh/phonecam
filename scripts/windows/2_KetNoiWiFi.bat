@echo off
rem Connect to the iPhone over Wi-Fi. Enter the IP shown in the PhoneCam app.
cd /d "%~dp0"
set /p IP=Nhap IP cua iPhone: 
phonecam_receiver.exe %IP%
pause
