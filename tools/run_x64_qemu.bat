@echo off
rem TessronOS
rem Copyright (C) 2026 satromi
rem This software is distributed under the T-License 2.2.
rem
rem run_x64_qemu.bat -- run the x64 image of TessronOS in QEMU for Windows
rem
rem Put this file in the folder with TessronOS-x64-R*.zip or the .img in it
rem and double-click it, or drop an .img on it. With no .img in the folder,
rem it extracts the newest TessronOS-x64-R*.zip there first. The serial
rem console is written to tessronos-serial.log next to the image.
rem
rem   run_x64_qemu.bat [image]
rem
rem   TESSRONOS_QEMU  folder of QEMU for Windows (default C:\Program Files\qemu)
rem   TESSRONOS_MEM   memory of the machine (default 2G)
rem   TESSRONOS_ARGS  more options for QEMU, appended to the command line

setlocal
set "QEMU_DIR=C:\Program Files\qemu"
if defined TESSRONOS_QEMU set "QEMU_DIR=%TESSRONOS_QEMU%"
set "MEM=2G"
if defined TESSRONOS_MEM set "MEM=%TESSRONOS_MEM%"

set "IMG="
if not "%~1"=="" set "IMG=%~f1"
cd /d "%~dp0"

if not defined IMG for %%f in (TessronOS-x64-R*.img) do set "IMG=%%~ff"
if defined IMG goto have_img
set "ZIP="
for %%z in (TessronOS-x64-R*.zip) do set "ZIP=%%~fz"
if not defined ZIP goto no_img
echo Extracting %ZIP% ...
"%SystemRoot%\System32\tar.exe" -xf "%ZIP%"
for %%f in (TessronOS-x64-R*.img) do set "IMG=%%~ff"
if not defined IMG goto no_img

:have_img
if not exist "%IMG%" goto no_img
if not exist "%QEMU_DIR%\qemu-system-x86_64.exe" goto no_qemu
if not exist "%QEMU_DIR%\share\edk2-x86_64-code.fd" goto no_qemu
for %%f in ("%IMG%") do set "LOG=%%~dpf"
set "LOG=%LOG%tessronos-serial.log"

rem QEMU for Windows is an x64 program. On Windows for ARM it runs under the
rem x64 emulation of Windows and emulates the x64 CPU again, too slow to boot.
set "ARCH=%PROCESSOR_ARCHITECTURE%"
if defined PROCESSOR_ARCHITEW6432 set "ARCH=%PROCESSOR_ARCHITEW6432%"
if /i "%ARCH%"=="ARM64" (
  echo This is Windows for ARM. QEMU for Windows runs here only under emulation
  echo and TessronOS does not get as far as its screen. Use a PC with an x64 CPU.
  echo Press a key to start QEMU anyway, or close this window.
  pause
)

echo Image : %IMG%
echo Memory: %MEM%
echo Log   : %LOG%
echo Starting QEMU. Do not close this window while TessronOS runs.
"%QEMU_DIR%\qemu-system-x86_64.exe" -M q35 -cpu max -smp 4 -m %MEM% -rtc base=localtime ^
  -drive "if=pflash,format=raw,readonly=on,file=%QEMU_DIR%\share\edk2-x86_64-code.fd" ^
  -drive "file=%IMG%,format=raw" ^
  -device qemu-xhci -device usb-kbd -device usb-tablet ^
  -netdev user,id=net0 -device virtio-net-pci,netdev=net0 ^
  -serial "file:%LOG%" %TESSRONOS_ARGS%
if errorlevel 1 (
  echo QEMU stopped with an error. See the message above.
  pause
  exit /b 1
)
exit /b 0

:no_img
echo No TessronOS-x64-R*.img or TessronOS-x64-R*.zip in %CD%.
echo Put this file in the folder with the downloaded zip, or drop the .img on it.
pause
exit /b 1

:no_qemu
echo QEMU for Windows is not in %QEMU_DIR%.
echo Install it from https://qemu.weilnetz.de/w64/ or set TESSRONOS_QEMU to its folder.
pause
exit /b 1
