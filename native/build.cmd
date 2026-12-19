@echo off
setlocal

set "VS_VCVARSALL=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat"
set "CMAKE_EXE=C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
set "NINJA_EXE=C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"

if not exist "%VS_VCVARSALL%" (
    echo ERROR: Could not find vcvarsall.bat at %VS_VCVARSALL%
    exit /b 1
)

call "%VS_VCVARSALL%" x64_x86 || exit /b 1

set "SRC_DIR=%~dp0"
set "SRC_DIR=%SRC_DIR:~0,-1%"
set "BUILD_DIR=%SRC_DIR%\build"

if not exist "%BUILD_DIR%\CMakeCache.txt" (
    "%CMAKE_EXE%" -S "%SRC_DIR%" -B "%BUILD_DIR%" -G Ninja ^
        -DCMAKE_MAKE_PROGRAM="%NINJA_EXE%" ^
        -DCMAKE_BUILD_TYPE=Release ^
        -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded || exit /b 1
)

if /I "%~1"=="ui" (
    "%CMAKE_EXE%" --build "%BUILD_DIR%" --config Release --target _QuetzUI_ui || exit /b 1
    echo.
    echo Payload rebuilt: %SRC_DIR%\..\libs\_QuetzUI_ui.dll  ^(run //quetz hotreload in-game^)
) else (
    "%CMAKE_EXE%" --build "%BUILD_DIR%" --config Release || exit /b 1
    echo.
    echo Build succeeded: _QuetzUI.dll + _QuetzUI_ui.dll
)
exit /b 0
