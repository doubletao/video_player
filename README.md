# video_player

基于 Qt 的本地视频媒体库：播放完全交给本机安装的 VLC（完整 VLC 界面与快捷键），本应用负责媒体发现、文件夹级进度记忆、历史管理与自动下一集。

## 功能概览

- **播放**：拉起本机 VLC 播放（完整 VLC 界面，进度条/暂停/快捷键均用 VLC 自带），通过 rc 接口只读轮询进度，不干预播放控制
- **播放列表（核心）**：
  - 按**文件夹**记录播放历史，JSON 持久化于 exe 同级 `config/` 目录（`config.json` / `history.json`）
  - 启动展示全部历史，支持继续播放、删除记录、失效路径提示与清理
  - **多级目录树**：打开剧集根目录即可看到各季作为子节点、集作为叶子；双击集从该集起播，双击季展开/收起
  - **手动排序**：任意层级「上移/下移」调整同层顺序并持久化，播放队列与自动下一集按此顺序
  - 递归扫描（跳过隐藏目录、无视频子树剪枝），自然排序（E02 在 E10 之前，无补零 1/2/…/10/…/22 亦正确）挂入队列
  - 队列按树的显示顺序跨季展平，**第一季播完自动进入下一季**
  - 播完自动下一集；进度 ≥「看完百分比」视为已看
  - 片头 N 秒自动跳过（`--start-time`）；片尾剩余 N 秒自动切下一集
- **打开方式**：单文件 / 整个文件夹（单文件入队其所在文件夹）
- **设置**：VLC 安装路径（`vlc.exe`），看完百分比/片头/片尾可在 `config.json` 配置

## 技术栈

| 组件 | 选型 |
|------|------|
| 语言/框架 | C++17 · Qt 5.15.2 (msvc2019_64) |
| 播放 | 外部 VLC 3.x（`--extraintf=rc`，TCP rc 接口轮询 `is_playing`/`get_time`/`get_length`） |
| 通信 | QTcpSocket（rc 协议）· QProcess（VLC 生命周期） |
| 构建 | CMake |

## 构建

### 依赖

- Visual Studio 2019+（含 C++ 桌面开发）
- Qt 5.15.2 msvc2019_64（示例路径 `C:\Qt\5.15.2\msvc2019_64`）
- CMake 3.21+
- 本机 VLC（示例路径 `D:\program\VLC\vlc.exe`，首次使用在界面「设置 VLC 路径」中选择）

### 步骤

```powershell
# 配置
cmake -B build -S . -DCMAKE_PREFIX_PATH=C:\Qt\5.15.2\msvc2019_64

# 构建
cmake --build build --config Release
```

或直接双击/执行根目录下的 `build.bat`（VS 与 Qt 路径集中在脚本开头配置，默认本机路径）。

### 运行

```powershell
.\build\Release\video_player.exe
# 或直接指定媒体/文件夹
.\build\Release\video_player.exe D:\media\movie\某剧
```

## 目录结构

```
src/
├── main.cpp        页面切换与命令行入口
├── playlist/       文件夹级播放历史（JSON）、递归目录树扫描
├── vlc/            VLC 进程与 rc 协议封装（轮询进度、程序化退出）
├── config/         全局配置（VLC 路径、看完%/片头/片尾）
└── ui/             历史页、VLC 控制面板
docs/               需求与设计文档
```

## 文档

- [需求与设计](docs/design.md)
