@echo off
setlocal
if defined VCToolsInstallDir goto ready
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "WARP_CITY_VS=%%i"
if not defined WARP_CITY_VS exit /b 1
call "%WARP_CITY_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:ready
cd /d "%~dp0.."
if not exist build\city-controls-tests mkdir build\city-controls-tests
cl /nologo /O2 /Gy /W3 /EHsc /std:c++20 /utf-8 /MT /DUNICODE /D_UNICODE /arch:AVX2 ^
 tests\city_controls_tests.cpp src\city.cpp src\views.cpp src\slices.cpp src\model.cpp ^
 /Fobuild\city-controls-tests\ /Fe:build\city-controls-tests\city_controls_tests.exe /link /OPT:REF /OPT:ICF user32.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib || exit /b 1
build\city-controls-tests\city_controls_tests.exe
exit /b %errorlevel%
