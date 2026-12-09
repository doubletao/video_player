@echo off
setlocal EnableExtensions

rem ======================= 配置区（按本机环境手动修改） =======================
rem Visual Studio 的 64 位环境初始化脚本（VS2019 Community 默认路径）
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat"

rem Qt 安装目录（对应 VS2019 的 msvc2019_64 套件）
set "QTDIR=C:\Qt\5.15.2\msvc2019_64"

rem 构建目录（相对项目根目录）与构建类型（Release / Debug）
set "BUILD_DIR=build"
set "BUILD_TYPE=Release"

rem CMake 生成器与平台；VS2019 用 "Visual Studio 16 2019"，VS2022 用 "Visual Studio 17 2022"
rem 仅在 BUILD_DIR 尚不存在时使用，已有构建目录会自动沿用其原有生成器设置
set "GENERATOR=Visual Studio 16 2019"
set "ARCH=x64"
rem =========================================================================

set "CMAKE=cmake"

pushd "%~dp0"

echo [1/3] 检查构建环境...
if not exist "%VCVARS%" goto :no_vcvars
if not exist "%QTDIR%\bin\qmake.exe" goto :no_qt
rem vcvars 依赖 vswhere.exe，部分环境 PATH 中缺失，这里兜底补上（不影响自定义 VS 路径）
set "VSWHERE_DIR=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
if exist "%VSWHERE_DIR%\vswhere.exe" set "PATH=%VSWHERE_DIR%;%PATH%"
where %CMAKE% >nul 2>nul
if errorlevel 1 goto :no_cmake

echo [2/3] 初始化 Visual Studio 编译环境并配置 CMake...
call "%VCVARS%" >nul
if errorlevel 1 goto :bad_vcvars
if exist "%BUILD_DIR%\CMakeCache.txt" goto :reconfigure
%CMAKE% -S . -B "%BUILD_DIR%" -G "%GENERATOR%" -A %ARCH% -DCMAKE_PREFIX_PATH="%QTDIR%"
goto :check_cfg

:reconfigure
rem 复用已有构建目录：不再指定 -G/-A，避免平台不匹配错误
%CMAKE% -S . -B "%BUILD_DIR%" -DCMAKE_PREFIX_PATH="%QTDIR%"

:check_cfg
if errorlevel 1 goto :cfg_failed

echo [3/3] 编译...
%CMAKE% --build "%BUILD_DIR%" --config %BUILD_TYPE%
if errorlevel 1 goto :build_failed

echo.
echo 构建成功：%BUILD_DIR%\%BUILD_TYPE%\video_player.exe
popd
exit /b 0

:no_vcvars
echo [错误] 找不到 Visual Studio 环境脚本：%VCVARS%
echo        请修改脚本顶部的 VCVARS 配置。
goto :fail
:no_qt
echo [错误] Qt 目录无效：%QTDIR%
echo        请修改脚本顶部的 QTDIR 配置。
goto :fail
:no_cmake
echo [错误] PATH 中找不到 cmake，请安装 CMake 3.21+ 或将其加入 PATH。
goto :fail
:bad_vcvars
echo [错误] vcvars64.bat 执行失败，请检查 VCVARS 配置是否与已安装的 VS 匹配。
goto :fail
:cfg_failed
echo [错误] CMake 配置失败。若 %BUILD_DIR% 目录由其他生成器创建过，请先删除该目录再试。
goto :fail
:build_failed
echo [错误] 编译失败。
goto :fail

:fail
popd
exit /b 1
