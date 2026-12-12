@echo off
setlocal
cd /d "%~dp0"
title 构建 BiliWinCpp 安装包

echo ============================================
echo   构建 BiliWinCpp 安装包
echo ============================================
echo.

if not exist "..\BiliWinCpp.exe" (
    echo [错误] 找不到 ..\BiliWinCpp.exe，请先运行项目根目录的 build.bat
    pause
    exit /b 1
)

echo [1/3] 生成图标（16 ~ 256）...
where ffmpeg >nul 2>&1
if errorlevel 1 (
    echo [错误] PATH 中没有 ffmpeg.exe，无法缩放图标
    pause
    exit /b 1
)
for %%S in (16 24 32 48 64 128 256) do (
    ffmpeg -y -loglevel error -i "assets\logo-src.png" -vf "scale=%%S:%%S:flags=lanczos" -pix_fmt rgba "assets\i%%S.png"
    if errorlevel 1 (
        echo [错误] 生成 %%S 像素图标失败
        pause
        exit /b 1
    )
)

echo [2/3] 组装 ICO 与中文语言文件...
where python >nul 2>&1
if errorlevel 1 (
    echo [错误] PATH 中没有 python
    pause
    exit /b 1
)
python gen_ico.py
if errorlevel 1 (
    pause
    exit /b 1
)
rem exe 的程序图标是 windres 从这个 ico 打包进去的，同步一份到 res\
copy /y assets\app.ico ..\res\app.ico >nul
echo       提示：若刚刚重新生成了图标，请再运行一次 ..\build.bat 把新图标写进 exe
python gen_isl.py
if errorlevel 1 (
    pause
    exit /b 1
)

echo [3/3] 编译安装包...
set "ISCC=%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" set "ISCC=%ProgramFiles%\Inno Setup 6\ISCC.exe"
if not exist "%ISCC%" (
    echo [错误] 未找到 Inno Setup 6 的 ISCC.exe
    echo        安装方法：winget install JRSoftware.InnoSetup
    pause
    exit /b 1
)
"%ISCC%" BiliWinCpp.iss
if errorlevel 1 (
    echo [错误] 编译失败，请查看上面的提示
    pause
    exit /b 1
)

echo.
echo 完成：%~dp0dist\BiliWinCpp_Setup_1.0.0.exe
echo.
pause
exit /b 0
