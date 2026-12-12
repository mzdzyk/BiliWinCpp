# BiliWinCpp

B 站视频 / 音频下载器。C++ 下载内核 + WebView2 界面层，界面观感与文字清晰度和 B 站客户端、Steam 这类成熟软件同一套技术路线。

交付物只有一个文件：`BiliWinCpp.exe`。前端 HTML/CSS/JS、DPI 清单、WebView2 引导库全部内嵌在这一个 exe 里，拷贝单个文件即可运行，不需要任何随附 dll。

![首页](docs/screenshots/01-home.png)

| 站内搜索（滚动续拉） | 视频详情与清晰度选择 |
|---|---|
| ![搜索](docs/screenshots/02-search.png) | ![详情](docs/screenshots/03-detail.png) |

| 扫码登录 | 下载进度 |
|---|---|
| ![登录](docs/screenshots/04-login.png) | ![下载](docs/screenshots/07-downloading.png) |

## 功能

- **链接解析**：粘贴 `BV` 号或完整 URL，自动识别分 P
- **站内搜索**：滚到底自动续拉下一页，累积显示，最多 50 页 / 1000 条（接口服务端限制）
- **清晰度选择**：未登录最高 480P，扫码登录后解锁 1080P 及以上
- **音频单独下载**：只要 m4a，不需要 ffmpeg
- **多线程分片下载**：Range 请求并行拉流，带进度、速率、剩余时间
- **ffmpeg 合流**：音视频自动合成 MP4（可选，需自备 `ffmpeg.exe`）
- **两种分发形态**：程序本体只有一个 exe，无 dll 依赖，单独拷走就能跑（绿色版）；另提供标准安装包，装完有开始菜单快捷方式和卸载项。装与不装，功能完全一致
- **DPI 无损**：Per-Monitor V2，125% / 150% / 200% 缩放下文字不糊

## 为什么之前的原生界面会糊

上一版是纯 Win32 + GDI：控件文字用 GDI 位图字体绘制，窗口又是 DPI-unaware，系统在 125% / 150% 缩放下把整个窗口当位图拉伸，所以文字必然发虚、控件边缘必然模糊——换字体、调字号都救不回来。这是渲染管线的层级问题，不是参数问题。

## 现在的做法（成熟客户端同款）

| 层 | 技术 | 作用 |
|---|---|---|
| 界面 | WebView2（Chromium）+ HTML/CSS | 布局、动画、控件全部矢量，文字由 DirectWrite 逐字形栅格化 |
| 窗口 | 无边框 + DWM 圆角投影 + `WM_NCCALCSIZE` / `WM_NCHITTEST` | 现代外观，可拖拽、可缩放、贴边最大化 |
| DPI | `SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2)` + 物理像素换算 | 1 DIP 恒等于 1/96 英寸，125%/150%/200% 都不缩放位图 |
| 内核 | 原生 C++（WinHTTP / MD5 / WBI 签名 / DASH） | 搜索、解析、扫码登录、多线程分片下载、ffmpeg 合流 |
| 桥接 | `PostWebMessageAsJson` ↔ `WebMessageReceived` | 前后端用 JSON 消息通信，界面与内核完全解耦 |

前端资源（`web/`）与 WebView2 引导库（`vendor/webview2/WebView2Loader.x64.dll`）在构建时通过 `res/web.rc` 以 RCDATA 打包进 exe：界面资源直接读内存，引导库在首次运行时释放到 `%LOCALAPPDATA%\BiliWinCpp\WebView2Loader.<大小>.dll` 再加载（文件名带大小，多实例/升级都不冲突）。因此交付只需一个 exe；如果 exe 同目录存在 `web/` 文件夹，则优先读磁盘，方便改样式不用重编译。

## 安装包（EXE 安装程序）

`install\dist\BiliWinCpp_Setup_1.0.6.exe`（约 2.6 MB）是标准的 Windows 安装程序，双击即用：

| 项目 | 说明 |
|---|---|
| 安装位置 | 默认 `%LOCALAPPDATA%\Programs\BiliWinCpp`，**不需要管理员权限、不弹 UAC** |
| 全用户安装 | 命令行加 `/ALLUSERS` 可装到 `C:\Program Files`（提权一次） |
| 快捷方式 | 开始菜单（含「卸载 BiliWinCpp」）+ 可选桌面图标 |
| 卸载 | 「设置 → 应用」或开始菜单里的卸载项，会询问是否一并删除配置 |
| 环境检查 | 安装前检测 WebView2 运行时，缺失时给出提示 |
| 签名 | 未做代码签名（本地构建产物），直接运行不会触发拦截；经网络传输后再运行可能出现「未知发布者」，点「更多信息 → 仍要运行」 |

重新出包（先 `build.bat` 编译 exe，再打安装包）：

```bat
build.bat
install\build_installer.bat
```

安装目录可写，默认下载目录就是 `安装目录\downloads`；若装到只读目录，程序自动回退到「视频\BiliWinCpp」。配置里记录的目录若被删除、或所在盘符已失效，启动时自动回退到默认目录，不会等到下载中途才报错。详细说明见 `install\README.md`。

## 目录结构

```
src/
  main.cpp                 进程入口（命令行、开发模式判定）
  app/
    host.h / host.cpp       窗口外壳、WebView2 引导、内嵌资源服务、消息桥、截图模式
    controller.h/.cpp       业务控制器：命令分发、线程调度、事件回推
  bili.h / bili.cpp         B 站接口：搜索分页、视频信息、playurl、WBI 签名、扫码登录、下载合流
  http.h / http.cpp         WinHTTP 封装：重定向、Range 分片、Set-Cookie、进度回调
  util.cpp / md5.h          编码转换、路径、时长格式化、MD5
  qrcodegen.c               二维码编码（MIT，单文件 C）
web/
  index.html / app.css / app.js   界面层（无框架，手写 CSS）
res/
  web.rc                    前端资源 + WebView2 引导库打包（RCDATA 101/102/103/104）
  app.manifest              PerMonitorV2 DPI 声明（MSVC 构建使用）
vendor/
  nlohmann/json.hpp         JSON
  webview2/WebView2.h + WebView2Loader.dll
install/
  BiliWinCpp.iss                Inno Setup 脚本（向导流程、快捷方式、卸载项、环境检查）
  ChineseSimplified.isl         简体中文语言文件（gen_isl.py 从 Default.isl 逐条翻译）
  assets/app.ico                多尺寸图标（16 ~ 256）
  build_installer.bat           一键重建安装包
  dist/                         成品安装包输出目录
  gen_isl.py / gen_ico.py       生成语言文件与 ICO
screenshots/                实际运行截图
```

## 构建

**Visual Studio 2022**：打开 `BiliWinCpp.sln`，选 `Release | x64` 直接生成（v143，C++17）。无需额外配置，`vendor/` 里的 WebView2 SDK 与 json 头文件已随仓库提供。

**MinGW-w64**：双击 `build.bat`，或命令行执行：

```bat
build.bat
```

构建前置：

| 依赖 | 用途 | 是否必需 |
|---|---|---|
| Visual Studio 2022 **或** MinGW-w64（g++ ≥ 11） | 编译 | 二选一 |
| 仓库内 `vendor/` | WebView2 SDK、nlohmann/json、qrcodegen | 已包含，无需下载 |
| [Inno Setup 6](https://jrsoftware.org/isinfo.php) | 打 EXE 安装包 | 仅出安装包时需要 |
| Python 3 | 生成简体中文语言文件、组装 ICO | 仅出安装包时需要 |

`vendor/webview2/WebView2Loader*.dll` 是微软随 SDK 分发的引导库，构建时会被压进 exe 的 RCDATA，所以仓库里必须保留它们。

## 运行

双击 `BiliWinCpp.exe`，不需要额外文件。

- 唯一系统依赖：**Microsoft Edge WebView2 运行时**（Windows 11 自带，Windows 10 多数随 Edge 安装；缺失时程序会提示）。MinGW 构建已用 `-static` 全静态链接，不再需要 `libwinpthread-1.dll` 之类的运行时 dll
- 可选依赖：`ffmpeg.exe`（放 exe 同目录或加入 PATH，仅"音视频合流成 MP4"需要；仅下载音频不需要）

- 搜索每页固定 20 条，这是 B 站接口的服务端限制（`pagesize=20`，传 `ps` / `page_size` 均无效，`numResults` 也被截到 1000、`numPages` 上限 50）。软件里滚到列表底部会自动续拉下一页并累积显示，最多可加载到 50 页 / 1000 条
- 未登录通常只能拿到 480P，扫码登录后可解锁 1080P 及以上
- 合流 MP4 需要 `ffmpeg.exe`；仅下载音频不需要
- 配置保存在 `%LOCALAPPDATA%\BiliWinCpp\config.ini`

## 验证用参数

程序内置了离屏验证通道，方便确认界面在真实像素下的表现：

```bat
BiliWinCpp.exe --shot out.png                  :: 载入后截图（走 DevTools 协议，真实合成像素）
BiliWinCpp.exe --page login --shot qr.png      :: 直接打开某页（home/search/download/login/settings）
BiliWinCpp.exe --shot-delay 30000 --shot dl.png:: 延时截图
BiliWinCpp.exe --eval "..."                    :: 载入后执行脚本，用于自动化验证交互
BiliWinCpp.exe --dev                            :: 强制读磁盘 web/ 目录
```

## 免责声明

- 本项目仅供**个人学习、技术研究与离线观看**使用，不得用于任何商业用途。
- 所有视频、音频、弹幕、封面等内容的著作权归 **哔哩哔哩** 及**相应 UP 主**所有。使用本工具下载的内容请勿二次上传、传播、售卖或用于任何侵犯著作权的行为。
- 请勿使用本工具进行批量抓取、绕过付费/会员内容、或对 B 站服务器造成压力的行为。因使用本工具产生的一切后果由使用者自行承担。
- 本项目与哔哩哔哩（bilibili）官方无任何关联，未获其授权或认可。
- 若权利人认为本项目侵犯其权益，请提 Issue 联系，会及时处理。

## 许可

[MIT License](LICENSE) © 2026 BiliWinCpp contributors

第三方组件：

| 组件 | 许可 | 用途 |
|---|---|---|
| [nlohmann/json](https://github.com/nlohmann/json) | MIT | JSON 解析 |
| [qrcodegen](https://github.com/nayuki/QR-Code-generator) | MIT | 登录二维码生成 |
| [WebView2 SDK](https://learn.microsoft.com/microsoft-edge/webview2/) | Microsoft 软件许可条款 | 界面渲染 |
| [Inno Setup](https://jrsoftware.org/isinfo.php) | Inno Setup License | 安装包 |
