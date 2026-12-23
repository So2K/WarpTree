@echo off
setlocal
if defined VCToolsInstallDir goto ready
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "WARP_RESPONSE_VS=%%i"
if not defined WARP_RESPONSE_VS exit /b 1
call "%WARP_RESPONSE_VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:ready
cd /d "%~dp0.."
if not exist build\responsiveness-tests mkdir build\responsiveness-tests
set "WARP_RESPONSE_FLAGS="
set "WARP_RESPONSE_TAG=current"
if /i not "%~1"=="--baseline" goto build
git show 6c803ba070881337379a72a39a96a5fa689897b1:src/app.cpp > build\responsiveness-tests\baseline_app.txt || exit /b 1
python -c "from pathlib import Path;p=Path('build/responsiveness-tests');t=(p/'baseline_app.txt').read_text(encoding='utf-8');a=t[t.index('void App::BuildAllFiles()'):t.index('void App::PrepareFilesAsync()')];b=t[t.index('void App::OnModel(Model* nm)'):t.index('uint32_t App::BubbleRoot()')];(p/'legacy_methods.inc').write_text((a+b).replace('void App::','void LegacyApp::'),encoding='utf-8')" || exit /b 1
set "WARP_RESPONSE_FLAGS=/DWT_RESPONSE_BASELINE"
set "WARP_RESPONSE_TAG=baseline"
:build
cl /nologo /O2 /Gy /W3 /EHsc /std:c++20 /utf-8 /MT /DUNICODE /D_UNICODE /arch:AVX2 %WARP_RESPONSE_FLAGS% ^
 tests\responsiveness_tests.cpp src\gfx.cpp src\views.cpp src\slices.cpp src\city.cpp src\search.cpp src\ltree.cpp src\galaxy.cpp src\glass.cpp src\graph.cpp src\fractal.cpp src\demo.cpp src\updater.cpp src\model.cpp src\scan.cpp src\scan_mft.cpp src\scan_walk.cpp src\bench.cpp src\crash.cpp src\disk_refresh.cpp ^
 /Fobuild\responsiveness-tests\ /Fe:build\responsiveness-tests\responsiveness_%WARP_RESPONSE_TAG%.exe /link /OPT:REF /OPT:ICF ^
 user32.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib d2d1.lib dwrite.lib d3d11.lib dxgi.lib d3dcompiler.lib windowscodecs.lib dwmapi.lib advapi32.lib uxtheme.lib dbghelp.lib shlwapi.lib winhttp.lib bcrypt.lib || exit /b 1
build\responsiveness-tests\responsiveness_%WARP_RESPONSE_TAG%.exe
exit /b %errorlevel%
