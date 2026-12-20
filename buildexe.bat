@echo off
rem Double-click to build OLEDTextFix-NoGhosting.exe: finds Visual Studio (C++ workload), sets it up and runs build.bat
setlocal
cd /d "%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VS="
if exist "%VSWHERE%" for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (
  echo Visual Studio with "Desktop development with C++" was not found.
  goto :end
)
set "PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || goto :fail
cd /d "%~dp0"
call "%~dp0build.bat" || goto :fail
del /q res\app.res main.obj 2>nul
echo.
echo Done: %~dp0OLEDTextFix-NoGhosting.exe
goto :end
:fail
echo.
echo Build failed. If it says "cannot open file 'OLEDTextFix-NoGhosting.exe'", quit the running app first.
:end
pause
