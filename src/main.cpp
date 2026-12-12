// main.cpp - 进程入口
// 只做三件事：解析命令行、判定是否使用磁盘资源（开发期热改样式）、交给 Host 运行。
#include <windows.h>
#include <shellapi.h>

#include <cstdlib>
#include <string>
#include <vector>

#include "app/host.h"

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    app::HostOptions options;

    wchar_t exePath[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (wchar_t* slash = wcsrchr(exePath, L'\\')) *slash = L'\0';
    if (GetFileAttributesW((std::wstring(exePath) + L"\\web").c_str()) != INVALID_FILE_ATTRIBUTES) {
        options.devWebRoot = true;
    }

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    // 兼容 "--key value" 与 "--key=value" 两种写法：
    // 带等号的先拆成两段再统一解析，避免手敲 --shot=a.png 时参数被整个忽略、
    // 程序进不了截图模式而一直挂着窗口。
    std::vector<std::wstring> args;
    for (int i = 1; argv && i < argc; ++i) {
        std::wstring arg = argv[i];
        if (arg.size() > 2 && arg[0] == L'-' && arg[1] == L'-') {
            const size_t eq = arg.find(L'=');
            if (eq != std::wstring::npos && eq > 2) {
                args.push_back(arg.substr(0, eq));
                args.push_back(arg.substr(eq + 1));
                continue;
            }
        }
        args.push_back(std::move(arg));
    }
    if (argv) LocalFree(argv);

    for (size_t i = 0; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        // 取下一个参数作为值（没有就保持默认）
        auto take = [&args, &i](std::wstring& out) {
            if (i + 1 >= args.size()) return false;
            out = args[++i];
            return true;
        };

        if (a == L"--shot") {
            options.screenshot = true;
            take(options.shotPath);
        } else if (a == L"--dev") {
            options.devWebRoot = true;
        } else if (a == L"--no-dev") {
            options.devWebRoot = false;
        } else if (a == L"--shot-delay") {
            std::wstring value;
            if (take(value)) options.shotDelayMs = static_cast<UINT>(_wtoi(value.c_str()));
        } else if (a == L"--page") {
            take(options.startPage);
        } else if (a == L"--eval") {
            take(options.evalJs);
        }
    }

    return app::Run(instance, options);
}
