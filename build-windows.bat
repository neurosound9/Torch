@echo off
setlocal
rem Needs Visual Studio 2022 or newer with "Desktop development with C++". Its own CMake and Git are used if there are no others.
cd /d "%~dp0"
rem Long paths break the build on Windows, so it is done in a short folder on the same drive.
set "OUT=%~d0\torch-build"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto novs
set "VS="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS goto novs
set "EXT=%VS%\Common7\IDE\CommonExtensions\Microsoft"

where cmake >nul 2>nul
if errorlevel 1 set "PATH=%PATH%;%EXT%\CMake\CMake\bin"
where cmake >nul 2>nul
if errorlevel 1 goto nocmake
where git >nul 2>nul
if errorlevel 1 set "PATH=%PATH%;%EXT%\TeamFoundation\Team Explorer\Git\cmd"
where git >nul 2>nul
if errorlevel 1 goto nogit

echo Building in %OUT%
rem The first run downloads the libraries. If the connection breaks off, it tries again.
cmake -S . -B "%OUT%" || cmake -S . -B "%OUT%" || cmake -S . -B "%OUT%" || goto failed
cmake --build "%OUT%" --config Release --parallel --target Torch TorchServer || goto failed
echo.
echo Done: %OUT%\Torch_artefacts\Release\Torch.exe
pause
exit /b 0

:novs
echo Visual Studio with C++ was not found.
echo Install Visual Studio Community (free) from https://visualstudio.microsoft.com
echo and select "Desktop development with C++" in its installer. Then run this file again.
pause
exit /b 1

:nocmake
echo CMake was not found. Open Visual Studio Installer, choose Modify, and in
echo "Desktop development with C++" select "C++ CMake tools for Windows".
echo Then run this file again.
pause
exit /b 1

:nogit
echo Git was not found. Install it from https://git-scm.com and run this file again.
pause
exit /b 1

:failed
echo.
echo The build failed. The first line with "error" above says why.
pause
exit /b 1
