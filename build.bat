@echo off
setlocal
where cl >nul 2>&1 && goto ready
set "VSW=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSW%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS ( echo Visual Studio C++ tools not found & exit /b 1 )
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:ready
cd /d "%~dp0"
if not exist build\obj mkdir build\obj
rc /nologo /fo build\obj\warptree.res res\warptree.rc || exit /b 1
cl /nologo /c /O1 /W3 /EHsc /utf-8 /MT /DUNICODE /D_UNICODE src\cpu.cpp /Fobuild\obj\cpu.obj || exit /b 1
cl /nologo /O2 /Oi /GL /Gy /W3 /EHsc /std:c++20 /utf-8 /MT /DUNICODE /D_UNICODE /arch:AVX2 /guard:cf /MP /Zi ^
   src\app.cpp src\gfx.cpp src\views.cpp src\slices.cpp src\city.cpp src\search.cpp src\ltree.cpp src\galaxy.cpp src\glass.cpp src\graph.cpp src\fractal.cpp src\demo.cpp src\updater.cpp src\model.cpp src\scan.cpp src\scan_mft.cpp src\scan_walk.cpp src\bench.cpp src\crash.cpp src\disk_refresh.cpp ^
   build\obj\cpu.obj build\obj\warptree.res /Fobuild\obj\ /Fe:build\WarpTree.exe ^
   /link /DEBUG:FULL /LTCG /OPT:REF /OPT:ICF /SUBSYSTEM:WINDOWS /guard:cf /CETCOMPAT /DEPENDENTLOADFLAG:0x800 /PDBALTPATH:WarpTree.pdb /MANIFEST:EMBED /MANIFESTINPUT:res\warptree.manifest ^
   user32.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib d2d1.lib dwrite.lib d3d11.lib dxgi.lib d3dcompiler.lib ^
   windowscodecs.lib dwmapi.lib advapi32.lib uxtheme.lib dbghelp.lib shlwapi.lib winhttp.lib bcrypt.lib
