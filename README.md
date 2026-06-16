# Pomodoro C++

番茄钟桌面应用，纯 C++ + WebView2，绿色免安装，单个 exe 即可运行。

## 功能

| 模块 | 说明 |
|------|------|
| 番茄钟计时 | 25 分钟专注 + 5 分钟休息，支持暂停/跳过 |
| 待办列表 | 添加/删除/完成待办事项，LocalStorage 持久化 |
| 背景音 | 内置 5 种白噪音（雨声/海浪/篝火/夏夜/河流），可自定义上传 |
| 音乐同步 | 自动读取 SMTC（Windows 媒体控制），同步显示网易云/QQ音乐 等外部播放器歌名、艺术家、歌词 |
| 歌词滚动 | 逐行同步 LRC 歌词，从网易云/QQ音乐 API 自动获取 |
| 专辑封面 | 同步外部播放器封面图片 |
| 播放历史 | 按播放次数排序，每日自动清零，localStorage 持久化 |
| 本地播放列表 | 双击播放本地音乐，支持退出回到外部模式 |
| 媒体键控制 | 点击本机按钮模拟键盘媒体键，控制外部播放器 播放/暂停/上下一首 |
| 无边框全屏 | 按 F10 切换纯全屏模式（无标题栏/无边框） |
| 自定义背景 | 支持视频/图片背景，调节透明度 |

## 快捷键

| 按键 | 功能 |
|------|------|
| `F10` | 无边框全屏切换 |
| `F11` | 开发者工具 |
| `Alt+F4` | 退出 |

## 构建

### 依赖
- Visual Studio 2022+ (含 C++ 桌面开发)
- CMake 3.20+
- WebView2 Runtime (Windows 11 自带，Windows 10 需安装)

### 构建步骤

```bash
# 1. 恢复 NuGet 包
nuget install Microsoft.Web.WebView2 -Version 1.0.3065.39 -OutputDirectory packages

# 2. CMake 配置 & 编译
mkdir build && cd build
cmake .. -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=Release
cmake --build . --config Release

# 3. 运行
.\Release\pomodoro.exe
```

或使用一键脚本：

```powershell
.\build_and_run.ps1          # 下载 SDK + 编译 + 运行
.\build_and_run.ps1 -Clean   # 清理重建
```

## 项目结构

```
pomodoro-cpp/
├── src/                    # C++ 源码
│   ├── main.cpp            # Win32 入口 + 窗口管理
│   ├── webview_host.cpp    # WebView2 宿主封装
│   ├── lyrics_fetcher.cpp  # 歌词/封面 API 拉取
│   ├── smtc_reader.cpp     # SMTC 播放状态读取
│   └── logger.h            # 调试日志
├── www/                    # 前端
│   └── index.html          # 完整单页应用
├── resources/              # Windows 资源文件 (.rc)
├── CMakeLists.txt
├── build_and_run.ps1       # 一键构建运行脚本
└── build_release.bat       # 快速构建脚本
```

## 技术栈

- **前端**: 原生 HTML/CSS/JS，无框架，WebView2 渲染
- **后端**: C++17, Win32 API, WebView2 SDK
- **构建**: CMake + MSVC, /MT 静态链接 CRT

## 许可

MIT License
