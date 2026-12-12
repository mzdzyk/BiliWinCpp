@echo off
rem ============================================================
rem  BiliWinCpp 构建脚本（MinGW-w64 x64）
rem  用法：双击本文件，或在命令行执行 build.bat
rem  依赖：g++ / windres（MinGW-w64 8.1 以上，支持 C++17）
rem ============================================================
chcp 65001 >nul
setlocal
cd /d "%~dp0"

where g++ >nul 2>nul
if errorlevel 1 (
    echo [错误] 未找到 g++，请先安装 MinGW-w64 并加入 PATH。
    pause
    exit /b 1
)
where windres >nul 2>nul
if errorlevel 1 (
    echo [错误] 未找到 windres，请检查 MinGW-w64 安装是否完整。
    pause
    exit /b 1
)

if not exist obj mkdir obj

echo [1/3] 编译前端资源与 WebView2 引导库（全部内嵌进 exe）...
rem 图标以 install\assets\app.ico 为源（gen_ico.py 产出），同步一份到 res\ 供 windres 打包。
if exist install\assets\app.ico copy /y install\assets\app.ico res\app.ico >nul
if not exist res\app.ico (
    echo [错误] 缺少 res\app.ico，请先运行 install\build_installer.bat 生成图标
    pause
    exit /b 1
)
pushd res
windres -I . -i web.rc -o ..\obj\web.o
if errorlevel 1 (popd & goto :failed)
popd

echo [2/3] 编译 C++ 内核与界面宿主（静态链接，无第三方 dll 依赖）...
g++ -std=c++17 -O2 -s ^
    -municode -mwindows -static ^
    -DNOMINMAX -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 ^
    -I. -Isrc -Ivendor -Ivendor\webview2 ^
    src\main.cpp ^
    src\app\host.cpp ^
    src\app\controller.cpp ^
    src\bili.cpp ^
    src\http.cpp ^
    src\util.cpp ^
    src\qrcodegen.c ^
    obj\web.o ^
    -o BiliWinCpp.exe ^
    -lwinhttp -lshell32 -lcomctl32 -lole32 -loleaut32 -luuid ^
    -ldwmapi -lshlwapi -lwindowscodecs -lgdi32 -luser32
if errorlevel 1 goto :failed

echo [3/3] 完成（WebView2Loader 已内嵌，无需再复制 dll）...

echo.
echo 构建完成：%~dp0BiliWinCpp.exe
echo 交付时只需要这一个 exe（前端资源与 WebView2Loader 都已内嵌）。
pause
exit /b 0

:failed
echo.
echo [错误] 构建失败，请查看上方编译器输出。
pause
exit /b 1
