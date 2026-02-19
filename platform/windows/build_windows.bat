@echo off
:: ============================================================
:: Windows ビルドスクリプト (MSVC 2022)
:: ============================================================
::
:: 前提条件:
::   - Visual Studio 2022 (MSVC)
::   - CMake 3.20+
::   - vcpkg (FFmpegインストール済み)
::     vcpkg install "ffmpeg[core,avformat,avcodec,swresample,swscale,avfilter]:x64-windows"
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
echo   pbVideoEngine Windows Build
echo   Build type: %BUILD_TYPE%
echo   Output: %BUILD_DIR%
echo ======================================================
echo.

:: ============================================================
:: vcpkg 確認
:: ============================================================
if "%VCPKG_ROOT%"=="" (
    set VCPKG_ROOT=C:\vcpkg
)

if not exist "%VCPKG_ROOT%\vcpkg.exe" (
    echo [ERROR] vcpkgが見つかりません: %VCPKG_ROOT%
    echo.
    echo インストール方法:
    echo   git clone https://github.com/microsoft/vcpkg.git C:\vcpkg
    echo   C:\vcpkg\bootstrap-vcpkg.bat
    echo   C:\vcpkg\vcpkg install "ffmpeg[core,avformat,avcodec,swresample,swscale,avfilter]:x64-windows"
    exit /b 1
)

echo [vcpkg] FFmpeg確認中...
"%VCPKG_ROOT%\vcpkg" list ffmpeg 2>nul | findstr "ffmpeg"
if errorlevel 1 (
    echo [INFO] FFmpegをインストールします...
    "%VCPKG_ROOT%\vcpkg" install "ffmpeg[core,avformat,avcodec,swresample,swscale,avfilter]:x64-windows"
)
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
    -DCMAKE_TOOLCHAIN_FILE="%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" ^
    -DVCPKG_TARGET_TRIPLET=x64-windows ^
    -DPBVE_BUILD_SHARED=ON ^
    -DPBVE_BUILD_TESTS=OFF ^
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
echo.
echo LGPL配布義務:
echo   1. pbVideoEngine.dll を動的リンクで配布すること
echo   2. FFmpegのDLL (avformat-xx.dll等) を同梱すること
echo   3. FFmpegのソースコードへのリンクまたはソースを提供すること
echo   4. LGPLライセンス文を同梱すること

endlocal
