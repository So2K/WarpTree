@echo off
rem Run from an administrator prompt: run_mft_fresh_tests.bat [folder on the drive to test]
setlocal
if defined VCToolsInstallDir goto ready
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "WARP_FRESH_VS=%%i"
if not defined WARP_FRESH_VS exit /b 1
call "%WARP_FRESH_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:ready
cd /d "%~dp0.."
if not exist build\mft-fresh-tests mkdir build\mft-fresh-tests
cl /nologo /O2 /W3 /EHsc /std:c++20 /utf-8 /MT /DUNICODE /D_UNICODE tests\mft_fresh_tests.cpp src\scan_mft.cpp /Fobuild\mft-fresh-tests\ /Fe:build\mft-fresh-tests\mft_fresh_tests.exe /link advapi32.lib || exit /b 1
if "%~1"=="" exit /b 0
build\mft-fresh-tests\mft_fresh_tests.exe "%~1" build\mft-fresh-tests\result.txt
type build\mft-fresh-tests\result.txt
