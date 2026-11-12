# 需求与设计

状态：已确认，作为实现依据。

## 1. 需求确认

### 1.1 产品定位

本地视频播放器，基于 FFmpeg SDK；播放列表管理为核心功能，本地保留全部播放记录。

### 1.2 已确认决策

| 项 | 结论 |
|----|------|
| 技术栈 | C++17 / Qt 5.15.2 (msvc2019_64) / FFmpeg / CMake |
| 记录粒度 | **按文件夹**记录；同一文件夹只保留一条，再次播放时**更新**同一条 |
| 界面结构 | **两层**：启动历史页 + 播放页 |
| 打开方式 | 支持单文件与整文件夹；文件夹扫描入队 |
| 目录扫描 | **仅当前目录，不递归**子文件夹 |
| 字幕范围 | 外挂同名字幕 + 内嵌软字幕轨；样式**轻量自研**渲染 |
| 快进快退 | 光标 ←/→，步长**全局可配置** |
| 音量 | 光标 ↑/↓，步长**全局可配置**；直接调节**系统音量**（非应用音量） |
| 看完判定 | 进度 ≥ 全局可配百分比（默认 95%）视为看完 |
| 片头片尾 | 两个**独立**全局配置：片头 N 秒（开播自动跳过）、片尾 N 秒（剩余 ≤ N 自动下一集） |
| 音轨 | 播放中可切换多音频轨 |
| 配置粒度 | 全部**全局**配置 |
| FFmpeg 引入 | CMake + **vcpkg manifest**，首次配置自动下载构建；尽量使用预编译/缓存包 |
| 构建系统 | CMake |

### 1.3 功能需求

#### 播放控制
- 播放 / 暂停
- 进度条：点击与拖放 seek（拖动中预览时间，**松手生效**）
- 快进 / 快退：`←` `→`，步长可配（默认 5s）；按钮 ±10s
- 倍速：0.25x–4x，变速不变调（视频 PTS 缩放 + 音频 atempo）
- 音量：`↑` `↓` 调节 Windows 系统主音量，步长可配（默认 5%）
- 快捷键扩展：`Shift+←/→` 大步长（默认 30s）、空格暂停、`F` 全屏等（M5）

#### 字幕
- 自动加载与视频同名的 `.srt` / `.ass` / `.ssa`
- 可手动打开外部字幕文件
- 可切换/关闭内嵌字幕轨
- 样式全局可配：字体、字号、颜色、描边、位置（底部/顶部）、背景

#### 音频轨
- 列出容器内全部音频流，播放中切换

#### 播放列表与历史（核心）
- 树形结构：根 = 文件夹条目；子 = 该目录下待播放视频队列
- 启动展示全部历史（可滚动），支持**删除**单条/清空
- **继续播放**：恢复上次文件与进度；懒加载同级目录视频为子节点队列
- 自动下一集：当前看完（≥ 看完百分比）或 EOS 后播放队列下一项
- 片头：开始播放时若 position < 片头 N 秒则自动跳到 N
- 片尾：剩余时间 ≤ 片尾 N 秒则自动切下一集（最后一集则停止/停在片尾）
- 打开新文件/文件夹：生成或更新对应文件夹条目
- 无效文件（被移动/删除）：列表中标记，打开时提示并可移除记录

### 1.4 非功能

- 多线程解码，UI 不卡顿
- 常见容器：mp4 / mkv / avi / webm / flv / ts 等 FFmpeg 支持格式
- 记录与配置存于 `%APPDATA%/<app>/`（QStandardPaths::AppDataLocation）
- 禁止 `rm -rf` 等破坏性命令；资源 RAII

## 2. 架构设计

### 2.1 模块

```
src/
├── main.cpp
├── core/
│   ├── PlayerCore.*        播放状态机与控制入口（线程边界）
│   ├── Demuxer.*           解封装、读包线程
│   ├── VideoDecoder.*      视频解码
│   ├── AudioDecoder.*      音频解码
│   ├── VideoRenderer.*     QOpenGLWidget，YUV420P 着色器
│   ├── AudioOutput.*       QAudioOutput 拉流
│   ├── SubtitleProcessor.* 外挂解析 + 内嵌轨 + 自研绘制
│   └── SystemVolume.*      IAudioEndpointVolume 系统音量
├── playlist/
│   ├── PlayHistory.*       文件夹级记录 CRUD + JSON
│   ├── DirectoryScanner.*  非递归扫描 + 扩展名过滤
│   └── PlaylistModel.*     QAbstractItemModel 树模型
├── config/
│   └── AppConfig.*         全局配置读写
└── ui/
    ├── HistoryWindow.*     启动页
    ├── PlayerWindow.*      播放页
    ├── ProgressSlider.*    进度条
    └── SettingsDialog.*    设置
```

### 2.2 数据模型

#### 播放历史 JSON（`history.json`）

```json
{
  "version": 1,
  "entries": [
    {
      "folderPath": "D:/Videos/Show S01",
      "lastFileName": "E01.mkv",
      "positionMs": 754000,
      "durationMs": 1440000,
      "lastPlayedAt": "2026-11-11T12:00:00",
      "watched": false
    }
  ]
}
```

- 主键：`folderPath`（规范化后的绝对路径）
- 更新策略：upsert（同文件夹覆盖）

#### 全局配置 JSON（`config.json`）

```json
{
  "seekStepSec": 5,
  "volumeStepPercent": 5,
  "watchedPercent": 95,
  "skipIntroSec": 90,
  "skipOutroSec": 120,
  "playbackSpeed": 1.0,
  "subtitle": {
    "fontFamily": "Microsoft YaHei",
    "fontSize": 24,
    "color": "#FFFFFF",
    "outline": 2,
    "position": "bottom",
    "background": false
  }
}
```

#### 树形列表

- Root：历史文件夹条目（HistoryWindow / PlayerWindow 侧栏）
- Child：DirectoryScanner 结果（懒加载，继续播放或展开时填充）
- 每个 child 状态：待播 / 当前 / 已看（进度 ≥ watchedPercent）

### 2.3 播放引擎线程模型

```
[Demux 线程] --packet queue--> [Video 解码] --frame queue--> [渲染：音频时钟对齐]
                     \------> [Audio 解码] --frame queue--> [QAudioOutput]
                     
主时钟 = 音频时钟（无音频时用外部时钟）
seek：flush 各解码器 + 重置时钟 + 从目标 pts 继续
倍速：video PTS / speed；audio 经 avfilter atempo 链
```

### 2.4 系统音量

- `IMMDeviceEnumerator` 取默认多媒体终端
- `IAudioEndpointVolume::put_MasterVolumeLevelScalar` / `Get`
- 步长：`volumeStepPercent`，范围 0–100%

### 2.5 vcpkg / FFmpeg

- `vcpkg.json` manifest：`ffmpeg`（avcodec/avformat/avutil/swresample/swscale/avfilter）
- 配置：`-DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake`
- 启用 vcpkg binary caching，尽量命中预编译缓存
- 链接：`ffmpeg` 提供的 `FFmpeg::avcodec` 等 target（或 pkg-config 等价物）

## 3. 里程碑

| 阶段 | 内容 | 验收 |
|------|------|------|
| M0 | 工程骨架 + vcpkg/FFmpeg + Qt 空窗口 | 配置构建成功并链接 FFmpeg |
| M1 | 解码渲染：视频 OpenGL + 音频 + 播放暂停 + 进度条 | mp4/mkv 正常播放 |
| M2 | 拖放 seek、←/→ 步进、↑/↓ 系统音量、倍速 | 对应功能生效 |
| M3 | 字幕（外挂+内嵌+样式）、音轨切换 | 显示与切换正确 |
| M4 | 历史 + 树形列表 + 扫描 + 自动下一集 + 看完% + 片头片尾 | 完整闭环回归 |
| M5 | 设置页、快捷键完善、失效文件清理、qss | 全功能回归 |

## 4. 风险

1. vcpkg 首次源码编译 FFmpeg 耗时长 → M0 先启动安装，期间并行开发
2. 极端倍速音质 → atempo 级联，限制 0.25–4x
3. 字幕与倍速/seek 对齐 → 字幕按主时钟 pts 取
4. 系统音量多设备/权限 → 使用默认多媒体设备

## 5. 回归清单（M4+）

- [ ] 播一半退出 → 重启见记录 → 继续播放恢复进度
- [ ] 继续播放展开同级目录队列，非递归
- [ ] 看完自动下一集；片尾 N 秒自动切
- [ ] 片头 N 秒自动跳过
- [ ] 删除历史条目
- [ ] 同文件夹再打开更新原记录
- [ ] 打开文件夹生成新记录
- [ ] 失效路径提示并可移除
