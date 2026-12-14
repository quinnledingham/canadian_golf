@echo off
setlocal
cd /d "%~dp0"

set SDL_SDK=libs\SDL3-3.4.16
set VK_HEADERS=libs\vulkan-headers-1.4.363

:: find MSVC, unless this is already a developer command prompt
where cl >nul 2>nul
if not errorlevel 1 goto have_cl

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VS_PATH="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS_PATH=%%i"
if not defined VS_PATH (
  echo build.bat: could not find Visual Studio with the C++ tools
  exit /b 1
)
call "%VS_PATH%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

:have_cl
if not exist build mkdir build

:: C4201 (nameless struct/union) is how the math types are written.
:: C4505 (unused static function) is expected when everything is one translation unit.
set CF=/nologo /std:c++20 /W4 /WX /wd4201 /wd4505 /Zi /MD /GR- /EHs-c- /DDEBUG /D_CRT_SECURE_NO_WARNINGS
set INCLUDES=/external:W0 /external:I ..\%SDL_SDK%\include /external:I ..\%VK_HEADERS%\include
set LF=/INCREMENTAL:NO /SUBSYSTEM:CONSOLE ..\%SDL_SDK%\lib\x64\SDL3.lib

pushd build
cl %CF% %INCLUDES% ..\golf_main.cpp /Fe:golf.exe /link %LF%
set BUILD_RESULT=%errorlevel%
if %BUILD_RESULT%==0 (
  cl %CF% /O2 ..\golf_test.cpp /Fe:golf_test.exe /link /INCREMENTAL:NO /SUBSYSTEM:CONSOLE
  call set BUILD_RESULT=%%errorlevel%%
)
popd
if not %BUILD_RESULT%==0 exit /b %BUILD_RESULT%

copy /y %SDL_SDK%\lib\x64\SDL3.dll build >nul
