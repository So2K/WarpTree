@echo off
rem Coverage guided fuzzing with libFuzzer, address and undefined behaviour sanitizers.
rem WT_LLVM: folder of an LLVM 20 for Windows. args: mft or model, seconds
setlocal
if not defined WT_LLVM ( echo set WT_LLVM to the LLVM folder & exit /b 1 )
where cl >nul 2>&1 && goto ready
set "WT_VSW=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%WT_VSW%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "WT_VS=%%i"
if not defined WT_VS exit /b 1
call "%WT_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:ready
cd /d "%~dp0.."
set "PATH=%WT_LLVM%\lib\clang\20\lib\windows;%WT_LLVM%\bin;%PATH%"
if not exist build\fuzz\%1 mkdir build\fuzz\%1
"%WT_LLVM%\bin\clang-cl.exe" /nologo /O1 /Zi -fsanitize=address,undefined,fuzzer -fno-sanitize=vptr -fno-sanitize-recover=undefined /D_DISABLE_VECTOR_ANNOTATION /D_DISABLE_STRING_ANNOTATION -w /EHsc /std:c++20 /utf-8 /MT /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /DWT_ONE_THREAD tests\fuzz_%1.cpp src\scan_walk.cpp src\model.cpp src\updater.cpp /Fobuild\fuzz\ /Fe:build\fuzz\fuzz_%1.exe /link psapi.lib advapi32.lib winhttp.lib bcrypt.lib || exit /b 1
set "ASAN_OPTIONS=quarantine_size_mb=32:detect_stack_use_after_return=0"
build\fuzz\fuzz_%1.exe build\fuzz\%1 -max_total_time=%2 -max_len=2048 -timeout=20 -rss_limit_mb=6000 -artifact_prefix=build\fuzz\bad-%1- -print_final_stats=1
exit /b %errorlevel%
