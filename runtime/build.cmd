@echo off
rem Usage: build.cmd [Release|RelWithDebInfo|Debug]
setlocal
set CONFIG=%1
if "%CONFIG%"=="" set CONFIG=Release
cd /d "%~dp0"
if exist "%~dp0build.local.cmd" (
	call "%~dp0build.local.cmd" || exit /b 1
)
if not "%VCINSTALLDIR%"=="" goto :have_vc
set "VS_DIR="
if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" (
	for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS_DIR=%%i"
)
if not defined VS_DIR set "VS_DIR=C:\Program Files\Microsoft Visual Studio\2022\Community"
call "%VS_DIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:have_vc
if not defined VCPKG_ROOT (
	if defined VS_DIR (
		set "VCPKG_ROOT=%VS_DIR%\VC\vcpkg"
	) else (
		set "VCPKG_ROOT=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\vcpkg"
	)
)
set EXTRA_ARGS=
if not "%COMMONLIB_SSE_PATH%"=="" set EXTRA_ARGS=%EXTRA_ARGS% "-DCOMMONLIB_SSE_PATH=%COMMONLIB_SSE_PATH%"
if not "%VCPKG_INSTALLED_DIR%"=="" set EXTRA_ARGS=%EXTRA_ARGS% "-DVCPKG_INSTALLED_DIR=%VCPKG_INSTALLED_DIR%"
if not "%VCPKG_MANIFEST_INSTALL%"=="" set EXTRA_ARGS=%EXTRA_ARGS% "-DVCPKG_MANIFEST_INSTALL=%VCPKG_MANIFEST_INSTALL%"
cmake -S . -B build\%CONFIG% -G Ninja -DCMAKE_BUILD_TYPE=%CONFIG% ^
	"-DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" ^
	-DVCPKG_TARGET_TRIPLET=x64-windows-static-md -DVCPKG_APPLOCAL_DEPS=OFF %EXTRA_ARGS% || exit /b 1
cmake --build build\%CONFIG% || exit /b 1
