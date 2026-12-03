@echo off
rem =====================================================================
rem  Set-ByosoftBootEnv.cmd - build environment for ByosoftBootPkg.
rem
rem  Usage (CMD):
rem    call tools\Set-ByosoftBootEnv.cmd
rem    build -p OvmfPkg\OvmfPkgX64.dsc -a X64 -t VS2019 -b DEBUG
rem
rem  WORKSPACE is the existing edk2 tree; PACKAGES_PATH adds this repo
rem  (ByosoftBootPkg) and the LvglPkg clone of MikeWuPing/UEFI_LVGL,
rem  which is expected next to this repo.
rem  Nothing is downloaded or installed here.
rem
rem  The defaults below are the paths of the machine this was developed on.
rem  Set the BYOSOFT_* variables before calling to override them.
rem =====================================================================

set REPO=%~dp0..\..
for %%I in ("%REPO%") do set REPO=%%~fI

if not defined BYOSOFT_EDK2           set BYOSOFT_EDK2=D:\AIProject\edk2
if not defined BYOSOFT_NASM           set BYOSOFT_NASM=D:\AIProject\gsetupmod\tools\nasm\
if not defined BYOSOFT_VS2019_PREFIX  set BYOSOFT_VS2019_PREFIX=C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Tools\MSVC\14.24.28314\
if not defined BYOSOFT_WINSDK10_PREFIX set BYOSOFT_WINSDK10_PREFIX=C:\Program Files (x86)\Windows Kits\10\bin\10.0.22621.0\

set WORKSPACE=%BYOSOFT_EDK2%
set EDK_TOOLS_PATH=%BYOSOFT_EDK2%\BaseTools
set PACKAGES_PATH=%BYOSOFT_EDK2%;%REPO%
set NASM_PREFIX=%BYOSOFT_NASM%

rem  VS2019: tools_def.txt resolves cl.exe as
rem  %VS2019_PREFIX%bin\Hostx86\x64\cl.exe and rc.exe as
rem  %WINSDK10_PREFIX%x86\rc.exe.
set VS2019_PREFIX=%BYOSOFT_VS2019_PREFIX%
set WINSDK10_PREFIX=%BYOSOFT_WINSDK10_PREFIX%

rem  INCLUDE/LIB for the compiler come from vcvars; skip it when cl is
rem  already on PATH (e.g. when called from a Developer Command Prompt).
where cl >nul 2>&1
if errorlevel 1 call "%BYOSOFT_VS2019_PREFIX%..\..\..\Auxiliary\Build\vcvarsall.bat" x86_amd64

cd /d %WORKSPACE%
call "%WORKSPACE%\edksetup.bat"
echo [Set-ByosoftBootEnv] WORKSPACE=%WORKSPACE%
echo [Set-ByosoftBootEnv] PACKAGES_PATH=%PACKAGES_PATH%
