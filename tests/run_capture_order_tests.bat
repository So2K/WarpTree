@echo off
setlocal
if defined VCToolsInstallDir goto ready
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "WARP_CAPTURE_VS=%%i"
if not defined WARP_CAPTURE_VS exit /b 1
call "%WARP_CAPTURE_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:ready
cd /d "%~dp0.."
if not exist build\capture-order-tests mkdir build\capture-order-tests
cl /nologo /O2 /W3 /EHsc /std:c++20 /utf-8 /MT /DUNICODE /D_UNICODE tests\capture_order_tests.cpp /Fobuild\capture-order-tests\ /Fe:build\capture-order-tests\capture_order_tests.exe /link user32.lib || exit /b 1
build\capture-order-tests\capture_order_tests.exe
exit /b %errorlevel%
