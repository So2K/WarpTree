@echo off
setlocal
if defined VCToolsInstallDir goto ready
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "WARPTREE_REFRESH_VS=%%i"
if not defined WARPTREE_REFRESH_VS exit /b 1
call "%WARPTREE_REFRESH_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:ready
cd /d "%~dp0.."
if not exist build\tests-refresh mkdir build\tests-refresh
cl /nologo /O2 /W4 /EHsc /std:c++20 /utf-8 /MT /DUNICODE /D_UNICODE tests\disk_refresh_tests.cpp src\model.cpp src\scan_walk.cpp /Fobuild\tests-refresh\ /Fe:build\tests-refresh\disk_refresh_tests.exe /link user32.lib || exit /b 1
build\tests-refresh\disk_refresh_tests.exe
exit /b %errorlevel%
