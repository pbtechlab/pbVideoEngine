@echo off
:: ============================================================
:: Windows ビルドスクリプト (MSVC 2022, Native-only)
:: ============================================================
::
:: 前提条件:
::   - Visual Studio 2022 (MSVC)
::   - CMake 3.20+
::   - Windows 10 SDK
::
:: 使い方:
::   build_windows.bat [Debug|Release]
::

setlocal enabledelayedexpansion

set BUILD_TYPE=%1
if "%BUILD_TYPE%"=="" set BUILD_TYPE=Release

set SCRIPT_DIR=%~dp0
set PROJECT_ROOT=%SCRIPT_DIR%..\..
set BUILD_DIR=%PROJECT_ROOT%\build\windows

echo ======================================================
echo   pbVideoEngine Windows Build (Native-only)
echo   Build type: %BUILD_TYPE%
echo   Output: %BUILD_DIR%
echo ======================================================
echo.

:: ============================================================
:: CMake設定
:: ============================================================
if not exist "%BUILD_DIR%" mkdir "%BUILD_DIR%"

cmake ^
    -S "%PROJECT_ROOT%" ^
    -B "%BUILD_DIR%" ^
    -G "Visual Studio 17 2022" ^
    -A x64 ^
    -DCMAKE_BUILD_TYPE=%BUILD_TYPE% ^
    -DPBVE_BUILD_SHARED=ON ^
    -DPBVE_BUILD_TESTS=ON ^
    -DCMAKE_INSTALL_PREFIX="%BUILD_DIR%\install"

if errorlevel 1 (
    echo [ERROR] CMake設定に失敗しました
    exit /b 1
)

:: ============================================================
:: ビルド
:: ============================================================
echo.
echo Building...
cmake --build "%BUILD_DIR%" --config %BUILD_TYPE% --parallel

if errorlevel 1 (
    echo [ERROR] ビルドに失敗しました
    exit /b 1
)

:: ============================================================
:: インストール
:: ============================================================
echo.
echo Installing...
cmake --install "%BUILD_DIR%" --config %BUILD_TYPE%

echo.
echo ======================================================
echo   [OK] ビルド完了
echo   DLL:    %BUILD_DIR%\install\bin\pbVideoEngine.dll
echo   LIB:    %BUILD_DIR%\install\lib\pbVideoEngine.lib
echo   ヘッダ: %BUILD_DIR%\install\include\pbVideoEngine\
echo ======================================================

endlocal
