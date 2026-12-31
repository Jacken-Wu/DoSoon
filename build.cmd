@echo off
setlocal
cd /d "%~dp0"
if not defined VSCMD_VER (
  for /f "tokens=*" %%I in ('"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath') do call "%%I\VC\Auxiliary\Build\vcvars64.bat"
)
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
 echo Requires an x64 Visual Studio C++ environment.
 exit /b 1
)
set "dest=build"
if /i "%2"=="preview" set "dest=build-preview"
if not exist "%dest%" mkdir "%dest%"
pushd "%dest%"
set "flags=/nologo /std:c++17 /permissive- /EHsc /utf-8 /W4 /O2 /MT /DUNICODE /D_UNICODE /DNOMINMAX /D_WIN32_WINNT=0x0A00 /I..\src"
set "libs=winsqlite3.lib windowsapp.lib advapi32.lib winhttp.lib crypt32.lib user32.lib winmm.lib comdlg32.lib mfplat.lib mfreadwrite.lib mfuuid.lib gdi32.lib gdiplus.lib shell32.lib imm32.lib comctl32.lib wtsapi32.lib ole32.lib shcore.lib"
rc /nologo /c65001 /fo app.res ..\src\app.rc || exit /b 1
cl %flags% /MP /c ..\src\store.cpp ..\src\cloud.cpp ..\src\main.cpp ..\src\dialogs.cpp ..\src\placement.cpp ..\src\sound.cpp ..\src\capture.cpp ..\src\ui.cpp ..\tests\benchmark.cpp || exit /b 1
link /nologo /manifest:embed /subsystem:windows /out:DoSoon.exe main.obj store.obj cloud.obj dialogs.obj placement.obj sound.obj capture.obj ui.obj benchmark.obj app.res %libs% || exit /b 1
.\DoSoon.exe --refresh-icon
if /i "%1"=="test" (
 cl %flags% ..\tests\test.cpp store.obj cloud.obj sound.obj %libs% /Fe:tests.exe || exit /b 1
 tests.exe || exit /b 1
)
popd
