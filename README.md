# BiliWinCpp

[![Release](https://img.shields.io/github/v/release/mzdzyk/BiliWinCpp?label=release)](https://github.com/mzdzyk/BiliWinCpp/releases/latest)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

Windows 桌面端的哔哩哔哩视频 / 音频下载器。C++ 下载内核 + WebView2 界面，单文件绿色版，另提供安装包。

![首页](docs/screenshots/01-home.png)

| 站内搜索（滚动续拉） | 视频详情与清晰度选择 |
|---|---|
| ![搜索](docs/screenshots/02-search.png) | ![详情](docs/screenshots/03-detail.png) |

| 扫码登录 | 下载进度 |
|---|---|
| ![登录](docs/screenshots/04-login.png) | ![下载](docs/screenshots/07-downloading.png) |

## 功能

- **链接解析**：粘贴 `BV` 号或完整 URL，自动识别分 P
- **站内搜索**：滚到底自动续拉下一页，累积显示
- **清晰度选择**：未登录最高 480P，扫码登录后可下载 1080P 及以上
- **音频单独下载**：只取 m4a，不需要 ffmpeg
- **多线程分片下载**：Range 请求并行拉流，带进度、速率、剩余时间
- **ffmpeg 合流**：音视频自动合成 MP4（可选，需自备 `ffmpeg.exe`）
- **单文件绿色版**：程序本体只有一个 exe，不依赖任何随附 dll，单独拷走即可运行
- **EXE 安装包**：可选的封装，提供开始菜单快捷方式与卸载项，功能与绿色版一致
- **高 DPI 适配**：Per-Monitor V2，125% / 150% / 200% 缩放下界面不失真

## 技术栈

| 层 | 实现 |
|---|---|
| 界面 | WebView2（Chromium）渲染手写的 HTML / CSS / JS，无前端框架 |
| 窗口 | 无边框窗口 + DWM 圆角投影，拖拽与边缘缩放交给系统的窗口移动循环 |
| 高 DPI | `SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2)` + 物理像素换算 |
| 内核 | C++17 + WinHTTP：WBI 签名、DASH 选流、Range 分片下载、扫码登录 |
| 桥接 | `PostWebMessageAsJson` / `WebMessageReceived`，前后端以 JSON 消息通信 |
| 打包 | 前端资源与 WebView2 引导库以 RCDATA 内嵌进 exe |

界面资源（`web/`）与 WebView2 引导库在构建时通过 `res/web.rc` 打包进 exe：界面资源直接从内存读取，引导库在首次运行时释放到 `%LOCALAPPDATA%\BiliWinCpp\WebView2Loader.<大小>.dll` 再加载，文件名带大小以避免多实例冲突。若 exe 同目录存在 `web/` 文件夹，则优先读磁盘，改样式无需重新编译。

## 获取与安装

**绿色版**：下载 [BiliWinCpp.exe](https://github.com/mzdzyk/BiliWinCpp/releases/latest/download/BiliWinCpp.exe)，放到任意目录双击运行，不写注册表。

**安装包**：下载 [BiliWinCpp_Setup_1.0.6.exe](https://github.com/mzdzyk/BiliWinCpp/releases/latest/download/BiliWinCpp_Setup_1.0.6.exe)，双击安装。

**源码**：[BiliWinCpp-1.0.6-src.zip](https://github.com/mzdzyk/BiliWinCpp/releases/latest/download/BiliWinCpp-1.0.6-src.zip)（含 `vendor/` 依赖），或在本页右上角 `Code → Download ZIP`。

| 项目 | 说明 |
|---|---|
| 安装位置 | 默认 `%LOCALAPPDATA%\Programs\BiliWinCpp`，不需要管理员权限，不弹 UAC |
| 全用户安装 | 命令行加 `/ALLUSERS` 可装到 `C:\Program Files`（需提权一次） |
| 快捷方式 | 开始菜单（含「卸载 BiliWinCpp」），可选桌面图标 |
| 卸载 | 「设置 → 应用」或开始菜单里的卸载项，会询问是否一并删除配置 |
| 环境检查 | 安装前检测 WebView2 运行时，缺失时给出提示 |
| 代码签名 | 未做签名，首次运行可能提示「未知发布者」，选择「更多信息 → 仍要运行」 |

## 运行依赖

| 依赖 | 说明 |
|---|---|
| **Microsoft Edge WebView2 运行时** | 必需。Windows 11 自带；Windows 10 多数随 Edge 安装，缺失时程序会提示 |
| **ffmpeg.exe** | 可选。仅「音视频合流成 MP4」需要，放在 exe 同目录或加入 `PATH` |

下载目录：默认是程序目录下的 `downloads`；若该目录不可写，自动回退到「视频\BiliWinCpp」。配置保存在 `%LOCALAPPDATA%\BiliWinCpp\config.ini`。

## 已知限制

- 搜索每页固定 20 条，这是 B 站接口的服务端限制（`pagesize=20`，传 `ps` / `page_size` 均无效；`numResults` 被截到 1000，`numPages` 上限 50）。软件在列表滚到底时自动续拉下一页
- 未登录通常只能拿到 480P
- 合流 MP4 需要 `ffmpeg.exe`

## 构建

**Visual Studio 2022**：打开 `BiliWinCpp.sln`，选择 `Release | x64` 生成（v143，C++17）。`vendor/` 内的 WebView2 SDK 与 json 头文件已随仓库提供，无需额外配置。

**MinGW-w64**：执行 `build.bat`。

| 依赖 | 用途 | 是否必需 |
|---|---|---|
| Visual Studio 2022 **或** MinGW-w64（g++ ≥ 11） | 编译 | 二选一 |
| 仓库内 `vendor/` | WebView2 SDK、nlohmann/json、qrcodegen | 已包含 |
| [Inno Setup 6](https://jrsoftware.org/isinfo.php) | 生成 EXE 安装包 | 仅出安装包时需要 |
| Python 3 | 生成简体中文语言文件、组装 ICO | 仅出安装包时需要 |

出安装包：

```bat
build.bat
install\build_installer.bat
```

`vendor/webview2/WebView2Loader*.dll` 是微软随 SDK 分发的引导库，构建时会被压进 exe 的 RCDATA，需要保留。

## 命令行参数

```bat
BiliWinCpp.exe --shot out.png                   :: 载入后截图
BiliWinCpp.exe --page login --shot qr.png        :: 直接打开指定页（home/search/download/login/settings）
BiliWinCpp.exe --shot-delay 30000 --shot dl.png  :: 延时截图
BiliWinCpp.exe --eval "..."                      :: 载入后执行脚本
BiliWinCpp.exe --dev                             :: 强制读取磁盘上的 web/ 目录
```

## 目录结构

```
src/
  main.cpp                  进程入口
  app/
    host.h / host.cpp        窗口外壳、WebView2 引导、内嵌资源服务、消息桥
    controller.h / .cpp      业务控制器：命令分发、线程调度、事件回推
  bili.h / bili.cpp          B 站接口：搜索、视频信息、playurl、WBI 签名、扫码登录、下载合流
  http.h / http.cpp          WinHTTP 封装：重定向、Range 分片、Set-Cookie、进度回调
  util.h / util.cpp          编码转换、路径、时长格式化
  md5.h                     MD5
  qrcodegen.c               二维码编码
web/
  index.html / app.css / app.js    界面层
res/
  web.rc                    前端资源 + WebView2 引导库打包
  app.manifest              PerMonitorV2 DPI 声明
vendor/
  nlohmann/json.hpp
  webview2/                 WebView2 SDK 与引导库
  qrcodegen/
install/
  BiliWinCpp.iss            Inno Setup 脚本
  ChineseSimplified.isl     简体中文语言文件
  assets/                   图标源文件与多尺寸 ICO
  build_installer.bat       一键出包
  gen_isl.py / gen_ico.py   生成语言文件与 ICO
docs/screenshots/           界面截图
```

## 免责声明

- 本项目仅供个人学习、技术研究与离线观看使用，不得用于任何商业用途。
- 所有视频、音频、弹幕、封面等内容的著作权归哔哩哔哩及相应 UP 主所有。下载的内容请勿二次上传、传播、售卖或用于任何侵犯著作权的行为。
- 请勿使用本工具进行批量抓取、绕过付费或会员内容、或对服务器造成压力的行为。因使用本工具产生的一切后果由使用者自行承担。
- 本项目与哔哩哔哩（bilibili）官方无任何关联，未获其授权或认可。
- 若权利人认为本项目侵犯其权益，请提交 Issue 联系处理。

## 许可

[MIT License](LICENSE) © 2026 BiliWinCpp contributors

第三方组件：

| 组件 | 许可 | 用途 |
|---|---|---|
| [nlohmann/json](https://github.com/nlohmann/json) | MIT | JSON 解析 |
| [qrcodegen](https://github.com/nayuki/QR-Code-generator) | MIT | 登录二维码生成 |
| [WebView2 SDK](https://learn.microsoft.com/microsoft-edge/webview2/) | Microsoft 软件许可条款 | 界面渲染 |
| [Inno Setup](https://jrsoftware.org/isinfo.php) | Inno Setup License | 安装包 |
