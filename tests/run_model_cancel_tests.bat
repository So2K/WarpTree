@echo off
setlocal
where cl >nul 2>&1 && goto ready
set "WT_VSW=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%WT_VSW%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "WT_VS=%%i"
if not defined WT_VS exit /b 1
call "%WT_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:ready
cd /d "%~dp0.."
if not exist build\tests-model-cancel mkdir build\tests-model-cancel
set "WT_MODEL_SOURCE=src\model.cpp"
set "WT_MODEL_FLAGS="
set "WT_MODEL_TAG=current"
if /i not "%~1"=="--baseline" goto build
git show 6c803ba070881337379a72a39a96a5fa689897b1:src/model.cpp > build\tests-model-cancel\baseline_model.cpp || exit /b 1
set "WT_MODEL_SOURCE=build\tests-model-cancel\baseline_model.cpp"
set "WT_MODEL_FLAGS=/DWT_MODEL_BASELINE"
set "WT_MODEL_TAG=baseline"
:build
cl /nologo /O2 /W4 /EHsc /std:c++20 /utf-8 /MT /DUNICODE /D_UNICODE /Isrc %WT_MODEL_FLAGS% tests\model_cancel_tests.cpp %WT_MODEL_SOURCE% /Fobuild\tests-model-cancel\ /Fe:build\tests-model-cancel\model_cancel_%WT_MODEL_TAG%.exe || exit /b 1
build\tests-model-cancel\model_cancel_%WT_MODEL_TAG%.exe
exit /b %errorlevel%
