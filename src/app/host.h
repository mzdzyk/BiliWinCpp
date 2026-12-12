// host.h - 应用宿主：无边框窗口 + WebView2 引导 + JS 消息桥
// 界面全部由 WebView2 里的 HTML/CSS 渲染（Chromium 合成的矢量文字，
// 任何 DPI 下都不会像 GDI 位图那样被拉伸模糊），C++ 只负责窗口外壳和业务内核。
#pragma once

#include <windows.h>

#include <functional>
#include <string>

namespace app {

struct HostOptions {
    bool screenshot = false;      // 离屏截图模式（用于验证界面像素）
    std::wstring shotPath;
    bool devWebRoot = false;      // 优先读取磁盘 web/ 目录（开发热改）
    float width = 1200.0f;        // 设计尺寸（DIP）
    float height = 820.0f;
    std::wstring startPage;       // 启动后直接打开的页面（验证用）
    std::wstring evalJs;          // 载入完成后执行的脚本（验证用）
    UINT shotDelayMs = 2600;      // 截图前等待时间（验证用）
};

// JS -> C++ 消息处理回调：入参是 JSON 文本（UTF-8）
using MessageHandler = std::function<void(const std::string&)>;

// 运行应用；返回进程退出码
int Run(HINSTANCE instance, const HostOptions& options);

// 以下接口供 Controller 在任意线程调用，内部自动切回 UI 线程
void EmitToJs(const std::string& jsonUtf8);
void InvokeOnUiThread(std::function<void()> action);

} // namespace app
