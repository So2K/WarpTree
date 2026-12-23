@echo off
setlocal
where cl >nul 2>&1 && goto ready
set "WT_VSW=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%WT_VSW%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "WT_VS=%%i"
if not defined WT_VS exit /b 1
call "%WT_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:ready
cd /d "%~dp0.."
if not exist build\robustness-tests mkdir build\robustness-tests
rem WT_ASAN_CL: a clang-cl with its address sanitizer, for the memory check (optional)
set "WT_CL=cl"
set "WT_ASAN="
if defined WT_ASAN_CL set "WT_CL=%WT_ASAN_CL%"
if defined WT_ASAN_CL set "WT_ASAN=/fsanitize=address /D_DISABLE_VECTOR_ANNOTATION /D_DISABLE_STRING_ANNOTATION"
"%WT_CL%" /nologo /O1 /Zi %WT_ASAN% /W3 /EHsc /std:c++20 /utf-8 /MT /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS tests\robustness_tests.cpp src\scan_walk.cpp src\model.cpp src\updater.cpp /Fobuild\robustness-tests\ /Fe:build\robustness-tests\robustness_tests.exe /link psapi.lib advapi32.lib winhttp.lib bcrypt.lib || exit /b 1
build\robustness-tests\robustness_tests.exe %1 %2
exit /b %errorlevel%
