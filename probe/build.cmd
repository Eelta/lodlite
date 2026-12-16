@echo off
rem Usage: build.cmd [Release|RelWithDebInfo|Debug]
setlocal
set CONFIG=%1
if "%CONFIG%"=="" set CONFIG=Release
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
set VCPKG_ROOT=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\vcpkg
if exist "%~dp0build.local.cmd" call "%~dp0build.local.cmd"
set EXTRA_ARGS=
if not "%COMMONLIB_SSE_PATH%"=="" set EXTRA_ARGS=%EXTRA_ARGS% "-DCOMMONLIB_SSE_PATH=%COMMONLIB_SSE_PATH%"
if not "%VCPKG_INSTALLED_DIR%"=="" set EXTRA_ARGS=%EXTRA_ARGS% "-DVCPKG_INSTALLED_DIR=%VCPKG_INSTALLED_DIR%"
if not "%VCPKG_MANIFEST_INSTALL%"=="" set EXTRA_ARGS=%EXTRA_ARGS% "-DVCPKG_MANIFEST_INSTALL=%VCPKG_MANIFEST_INSTALL%"
cmake -S . -B build\%CONFIG% -G Ninja -DCMAKE_BUILD_TYPE=%CONFIG% ^
	"-DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" ^
	-DVCPKG_TARGET_TRIPLET=x64-windows-static-md -DVCPKG_APPLOCAL_DEPS=OFF %EXTRA_ARGS% || exit /b 1
cmake --build build\%CONFIG% || exit /b 1
