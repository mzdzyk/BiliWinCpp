# BiliWinCpp 安装包（Inno Setup）

成品：`dist\BiliWinCpp_Setup_1.0.2.exe`（约 2.5 MB，单文件，含程序本体与图标）。

## 用户怎么装

1. 双击 `BiliWinCpp_Setup_1.0.2.exe`
2. 向导里选安装位置（默认 `%LOCALAPPDATA%\Programs\BiliWinCpp`，当前用户，不弹 UAC）
3. 勾选「创建桌面快捷方式」（默认已勾）
4. 点「安装」→「完成」，可顺手勾选「启动 BiliWinCpp」

卸载：开始菜单 → `BiliWinCpp` → `卸载 BiliWinCpp`，或「设置 → 应用 → 已安装的应用」。卸载会询问是否一并删除配置与登录状态（下载好的媒体文件始终保留）。

## 命令行参数

```bat
:: 装到 Program Files，给所有用户使用（会提权一次）
BiliWinCpp_Setup_1.0.2.exe /ALLUSERS

:: 全静默安装
BiliWinCpp_Setup_1.0.2.exe /VERYSILENT /SUPPRESSMSGBOXES

:: 指定安装目录
BiliWinCpp_Setup_1.0.2.exe /DIR="D:\Apps\BiliWinCpp"

:: 不要桌面图标
BiliWinCpp_Setup_1.0.2.exe /TASKS=""
```

> 注意：在 Git Bash / MSYS 里调用要给参数加 `MSYS_NO_PATHCONV=1`，否则 `/VERYSILENT` 会被当成 Unix 路径改写成 `C:/.../VERYSILENT`，安装程序会退化成交互模式。

## 目录说明

| 文件 | 用途 |
|---|---|
| `BiliWinCpp.iss` | Inno Setup 脚本：向导流程、快捷方式、卸载项、WebView2 环境检查、卸载时清理配置 |
| `ChineseSimplified.isl` | 简体中文界面文案，由 `gen_isl.py` 从 Inno 自带 `Default.isl` 的 289 条消息逐条翻译生成 |
| `gen_isl.py` | 重新生成中文语言文件（换了 Inno 版本后跑一次即可） |
| `gen_ico.py` | 把 `assets\i{size}.png` 组装成多尺寸 `app.ico`（16~256 七档，32bpp） |
| `assets\logo-src.png` | 图标源图（粉底白色播放三角） |
| `build_installer.bat` | 一键重建：生成图标 → 语言文件 → 编译安装包 |

## 重新出包

先编译 exe，再打安装包：

```bat
cd /d "路径\BiliWinCpp"
build.bat
install\build_installer.bat
```

产物在 `install\dist\`。改版本号只改 `BiliWinCpp.iss` 顶部的 `#define MyAppVer`。

### 程序图标的链路

exe 的图标来自 `res\app.ico`，由 `res\web.rc` 里的 `1 ICON "app.ico"` 打进去（**ID 必须是 1**：资源管理器、开始菜单、任务栏取的是资源表里 ID 最小的 `RT_GROUP_ICON`，换成别的名字或数字就会退回白纸图标）。`build.bat` 每次编译前会把 `install\assets\app.ico` 同步到 `res\app.ico`，所以：

- 只改了代码 → `build.bat` → `build_installer.bat`
- 改了图标（`assets\logo-src.png`）→ `build_installer.bat`（先生成 ico）→ `build.bat`（把新 ico 打进 exe）→ `build_installer.bat`（重新出包）

窗口侧的图标（任务栏、Alt+Tab、任务视图）在 `src\app\host.cpp` 里通过 `LoadAppIcon` 从 ID 1 按 DPI 尺寸取，并额外 `WM_SETICON` 指定——无边框窗口不会自动带图标，少了这一步就是空白方块。

## 工具链

需要 **Inno Setup 6**（已在本机装好，`%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe`）。缺失时：

```bat
winget install JRSoftware.InnoSetup
```

图标生成另外需要 `ffmpeg.exe` 与 `python`（`build.bat` 本身也用到它们）。

## 安装后的路径行为

安装目录可写（当前用户目录），所以默认下载目录是 `安装目录\downloads`。如果改用 `/ALLUSERS` 装进 `C:\Program Files`（只读），程序探测到不可写会自动回退到「视频\BiliWinCpp」；配置里记录的目录若被删除或盘符失效，启动时同样自动回退，不会等到下载中途才报错。

## 已验证

| 检查项 | 结果 |
|---|---|
| 静默安装 | exit 0，装到 `%LOCALAPPDATA%\Programs\BiliWinCpp`，含 `BiliWinCpp.exe` + `unins000.exe` |
| 开始菜单 | `BiliWinCpp` 与 `卸载 BiliWinCpp` 两个快捷方式，中文名正常 |
| 桌面快捷方式 | 已创建（勾选任务时） |
| 卸载项 | 注册表 `…\Uninstall\{6A1F3C2E-…}_is1`，显示名「BiliWinCpp 1.0.0」、发布者、图标、大小齐全 |
| 安装版运行 | 界面完整渲染，WebView2 正常，文字锐利（`screenshots/17-installed-final.png`） |
| 安装版下载 | 端到端拉取并合流成功，5.4 MB `m4a` 落在 `安装目录\downloads` |
| 卸载 | exit 0，目录与注册表项清除 |
| 目录回退 | 配置指向不存在的盘符时，自动切到默认下载目录（`screenshots/16-fallback.png`） |
