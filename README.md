# video_player

基于 FFmpeg + Qt 的本地视频播放器，核心为文件夹级播放历史与树形播放列表。

## 功能概览

- 播放：播放/暂停、进度条拖放 seek、快进快退、倍速（0.25x–4x）
- 控制：方向键 ←/→ 快进快退（步长可配）、↑/↓ 调节**系统音量**（步长可配）
- 字幕：外挂同名字幕（srt/ass/ssa）+ 内嵌软字幕轨，轻量自研样式渲染
- 音轨：多音频轨切换
- 播放列表（核心）：
  - 按**文件夹**记录播放历史，本地 JSON 持久化，启动展示在初始列表
  - 支持删除记录、继续播放
  - 继续播放时非递归扫描同级目录，将支持的视频挂入该条目队列
  - 播完自动下一集；达到「看完百分比」视为已看
  - 可配置跳过片头 N 秒、片尾剩余 N 秒自动切下一集
- 打开方式：单文件 / 整个文件夹

## 技术栈

| 组件 | 选型 |
|------|------|
| 语言/框架 | C++17 · Qt 5.15.2 (msvc2019_64) |
| 媒体 | FFmpeg（经 vcpkg 引入） |
| 视频渲染 | QOpenGLWidget + YUV 着色器 |
| 音频输出 | QAudioOutput |
| 系统音量 | Windows Core Audio（IAudioEndpointVolume） |
| 构建 | CMake + vcpkg manifest |

## 构建

### 依赖

- Visual Studio 2019+（含 C++ 桌面开发）
- Qt 5.15.2 msvc2019_64（示例路径 `C:\Qt\5.15.2\msvc2019_64`）
- CMake 3.21+
- vcpkg（首次配置自动引导/下载 FFmpeg；已启用 binary caching 以尽量命中预编译缓存）

### 步骤

```powershell
# 1. 引导 vcpkg（若尚未安装）
git clone https://github.com/microsoft/vcpkg C:\vcpkg
C:\vcpkg\bootstrap-vcpkg.bat

# 2. 配置（manifest 模式会在首次构建时安装 ffmpeg）
cmake -B build -S . `
  -DCMAKE_TOOLCHAIN_FILE=C:\vcpkg\scripts\buildsystems\vcpkg.cmake `
  -DCMAKE_PREFIX_PATH=C:\Qt\5.15.2\msvc2019_64 `
  -DVCPKG_TARGET_TRIPLET=x64-windows

# 3. 构建
cmake --build build --config Release
```

> 首次构建若无 vcpkg 二进制缓存，需从源码编译 FFmpeg，约 20–40 分钟。

### 运行

```powershell
.\build\Release\video_player.exe
```

## 目录结构

```
src/
├── core/       播放引擎（解复用/解码/渲染/同步/字幕/系统音量）
├── playlist/   播放历史、目录扫描、树形模型
├── config/     全局配置
└── ui/         历史页、播放页、设置页
docs/           需求与设计文档
```

## 文档

- [需求与设计](docs/design.md)
