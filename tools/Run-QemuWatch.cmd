@echo off
rem Run-QemuWatch.cmd - run the BYOSOFT boot animation in a QEMU window.
rem The animation plays once while the firmware boots (about 8 s) and then
rem holds the final frame; close the window and run this again to watch it.
rem Override with the QEMU and OVMF_FD environment variables if needed.
set REPO=%~dp0..
for %%I in ("%REPO%") do set REPO=%%~fI
if not defined QEMU set QEMU=C:\Program Files\qemu\qemu-system-x86_64.exe
if not defined OVMF_FD set OVMF_FD=D:\AIProject\edk2\Build\OvmfX64\DEBUG_VS2019\FV\OVMF.fd
if not exist "%REPO%\run_logs\watch" mkdir "%REPO%\run_logs\watch"
start "" "%QEMU%" -machine q35 -m 512M -smp 2 -vga none -device VGA,xres=1920,yres=1080 -bios "%OVMF_FD%" -serial "file:%REPO%\run_logs\watch\serial.log" -monitor none -no-reboot
