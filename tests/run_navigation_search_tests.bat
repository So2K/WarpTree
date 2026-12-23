@echo off
setlocal
if defined VCToolsInstallDir goto ready
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "WARP_NAV_VS=%%i"
if not defined WARP_NAV_VS exit /b 1
call "%WARP_NAV_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:ready
cd /d "%~dp0.."
if not exist build\navigation-search-tests mkdir build\navigation-search-tests
cl /nologo /O2 /Gy /W3 /EHsc /std:c++20 /utf-8 /MT /DUNICODE /D_UNICODE /arch:AVX2 ^
 tests\navigation_search_tests.cpp src\gfx.cpp src\views.cpp src\slices.cpp src\city.cpp src\search.cpp src\ltree.cpp src\galaxy.cpp src\glass.cpp src\graph.cpp src\fractal.cpp src\demo.cpp src\updater.cpp src\model.cpp src\scan.cpp src\scan_mft.cpp src\scan_walk.cpp src\bench.cpp src\crash.cpp src\disk_refresh.cpp ^
 /Fobuild\navigation-search-tests\ /Fe:build\navigation-search-tests\navigation_search_tests.exe /link /OPT:REF /OPT:ICF ^
 user32.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib d2d1.lib dwrite.lib d3d11.lib dxgi.lib d3dcompiler.lib windowscodecs.lib dwmapi.lib advapi32.lib uxtheme.lib dbghelp.lib shlwapi.lib winhttp.lib bcrypt.lib || exit /b 1
build\navigation-search-tests\navigation_search_tests.exe
exit /b %errorlevel%
