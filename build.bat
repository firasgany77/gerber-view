@echo off
rem Builds GerberView.exe with Visual Studio 2022 (MSVC) from a normal command prompt.
rem Result: out\build\x64-release\GerberView.exe
setlocal
set VSWHERE="%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`%VSWHERE% -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VSDIR=%%i
if not defined VSDIR (
  echo Visual Studio with the "Desktop development with C++" workload was not found.
  exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cmake --preset x64-release || exit /b 1
cmake --build --preset x64-release || exit /b 1
echo.
echo Built: %~dp0out\build\x64-release\GerberView.exe
