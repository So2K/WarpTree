@echo off
setlocal
if defined VCToolsInstallDir goto ready
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "WARP_MFT_TEST_VS=%%i"
if not defined WARP_MFT_TEST_VS exit /b 1
call "%WARP_MFT_TEST_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:ready
cd /d "%~dp0.."
if not exist build\mft-io-tests mkdir build\mft-io-tests
cl /nologo /O2 /W4 /EHsc /std:c++20 /utf-8 /MT /DUNICODE /D_UNICODE tests\mft_io_cancel_tests.cpp /Fobuild\mft-io-tests\ /Fe:build\mft-io-tests\mft_io_cancel_tests.exe /link advapi32.lib || exit /b 1
build\mft-io-tests\mft_io_cancel_tests.exe
exit /b %errorlevel%
