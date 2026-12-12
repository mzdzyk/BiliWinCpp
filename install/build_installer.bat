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

rem 版本号只从 iss 里读，避免提示文本和真实版本对不上
set "VER="
for /f "tokens=3 delims= " %%V in ('findstr /b /c:"#define MyAppVer" BiliWinCpp.iss') do set "VER=%%~V"
if not defined VER (
    echo [错误] 无法从 BiliWinCpp.iss 读取 MyAppVer
    pause
    exit /b 1
)

rem 同步一份到 dist\release，作为发版 / 上传 Release 的暂存目录
if not exist "dist\release" mkdir "dist\release"
copy /y "dist\BiliWinCpp_Setup_%VER%.exe" "dist\release\" >nul
copy /y "..\BiliWinCpp.exe" "dist\release\" >nul

echo.
echo 完成：%~dp0dist\BiliWinCpp_Setup_%VER%.exe
echo 暂存：%~dp0dist\release\
echo.
pause
exit /b 0
