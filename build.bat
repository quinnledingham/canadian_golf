@echo off
setlocal
cd /d "%~dp0"

set SDL_SDK=libs\SDL3-3.4.16
set VK_HEADERS=libs\vulkan-headers-1.4.363
set GLSLANG=libs\glslang-16.7.0\bin\glslang.exe
set CUI=libs\cui-1.5.0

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
set INCLUDES=/I . /external:W0 /external:I ..\%SDL_SDK%\include /external:I ..\%VK_HEADERS%\include /external:I ..\%CUI%
set LF=/INCREMENTAL:NO /SUBSYSTEM:CONSOLE ..\%SDL_SDK%\lib\x64\SDL3.lib cui.obj

pushd build
:: shaders become headers that are compiled into golf.exe
..\%GLSLANG% -V --quiet --vn scene_vert_spv -o scene.vert.h ..\assets\shaders\scene.vert
if errorlevel 1 ( popd & exit /b 1 )
..\%GLSLANG% -V --quiet --vn scene_frag_spv -o scene.frag.h ..\assets\shaders\scene.frag
if errorlevel 1 ( popd & exit /b 1 )
..\%GLSLANG% -V --quiet --vn ui_vert_spv -o ui.vert.h ..\assets\shaders\ui.vert
if errorlevel 1 ( popd & exit /b 1 )
..\%GLSLANG% -V --quiet --vn ui_frag_spv -o ui.frag.h ..\assets\shaders\ui.frag
if errorlevel 1 ( popd & exit /b 1 )
:: CUI is C, the one thing not in the single translation unit. It only changes with the library, so it is built once.
if not exist cui.obj (
  cl /nologo /std:c11 /O2 /MD /W0 /TC /DCUI_NO_APP /D_CRT_SECURE_NO_WARNINGS /c ..\%CUI%\cui.c /Fo:cui.obj
  if errorlevel 1 ( popd & exit /b 1 )
)
cl %CF% %INCLUDES% ..\golf_main.cpp /Fe:golf.exe /link %LF%
set BUILD_RESULT=%errorlevel%
if %BUILD_RESULT%==0 (
  cl %CF% /O2 ..\golf_test.cpp /Fe:golf_test.exe /link /INCREMENTAL:NO /SUBSYSTEM:CONSOLE
  call set BUILD_RESULT=%%errorlevel%%
)
popd
if not %BUILD_RESULT%==0 exit /b %BUILD_RESULT%

copy /y %SDL_SDK%\lib\x64\SDL3.dll build >nul
