// host.cpp - 无边框窗口 + WebView2 引导 + 内嵌资源服务 + JS 消息桥
#include "host.h"

#include "controller.h"
#include "../util.h"

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <shlobj.h>

#include <WebView2.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

namespace app {
namespace {

constexpr UINT WM_APP_EMIT = WM_APP + 0x11;
constexpr UINT WM_APP_INVOKE = WM_APP + 0x12;
constexpr UINT WM_APP_WINDOW_GESTURE = WM_APP + 0x13;   // 拖动/缩放：wParam 是命中码
constexpr wchar_t kHostUrl[] = L"https://biliwin.local/index.html";
constexpr wchar_t kClassName[] = L"BiliWinCppWebHost";
constexpr float kTitleBarHeight = 48.0f;   // HTML 标题栏高度（DIP），用于命中测试

// 手写 COM 回调基类：MinGW 下不依赖 WRL / __uuidof，接口都是单继承链，
// 因此把 this 直接作为 IUnknown 返回即可满足 WebView2 的调用约定。
template <class TInterface>
struct ComCallback : TInterface {
    std::atomic<ULONG> refs{1};
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = static_cast<IUnknown*>(static_cast<TInterface*>(this));
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG left = --refs;
        if (left == 0) delete this;
        return left;
    }
};

// ---------- WebView2Loader 动态加载 ----------
typedef HRESULT(STDMETHODCALLTYPE* CreateEnvFn)(
    PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
typedef HRESULT(STDMETHODCALLTYPE* GetVersionFn)(PCWSTR, LPWSTR*);

std::wstring ExeFolder() {
    wchar_t buffer[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    if (wchar_t* slash = wcsrchr(buffer, L'\\')) *slash = L'\0';
    return buffer;
}

// 把内嵌的 WebView2Loader.dll（RCDATA 104）释放到
// %LOCALAPPDATA%\BiliWinCpp\WebView2Loader.<大小>.dll 并返回路径。
// 文件名带大小，天然规避"旧版本残留"和"另一个实例正在使用该文件"两种冲突。
std::wstring ExtractEmbeddedLoader() {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(104), RT_RCDATA);
    if (!res) return std::wstring();
    const DWORD size = SizeofResource(nullptr, res);
    void* data = LockResource(LoadResource(nullptr, res));
    if (!data || size == 0) return std::wstring();

    wchar_t appData[MAX_PATH] = {0};
    std::wstring dir = GetEnvironmentVariableW(L"LOCALAPPDATA", appData, MAX_PATH) > 0
                           ? std::wstring(appData)
                           : ExeFolder();
    dir += L"\\BiliWinCpp";
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);

    const std::wstring path = dir + L"\\WebView2Loader." + std::to_wstring(size) + L".dll";
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) &&
        info.nFileSizeHigh == 0 && info.nFileSizeLow == size) {
        return path;  // 之前已经释放过，直接复用
    }

    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return std::wstring();
    DWORD written = 0;
    const BOOL okWrite = WriteFile(file, data, size, &written, nullptr);
    CloseHandle(file);
    return (okWrite && written == size) ? path : std::wstring();
}

struct Loader {
    HMODULE module = nullptr;
    CreateEnvFn createEnv = nullptr;
    GetVersionFn getVersion = nullptr;

    bool Load() {
        if (createEnv) return true;
        // 1) 同目录的 dll（用户想自己换版本时仍可选）
        module = LoadLibraryW((ExeFolder() + L"\\WebView2Loader.dll").c_str());
        // 2) 内嵌的那份（默认路径：单文件即可运行）
        if (!module) {
            const std::wstring extracted = ExtractEmbeddedLoader();
            if (!extracted.empty()) module = LoadLibraryW(extracted.c_str());
        }
        // 3) 系统 PATH 兜底
        if (!module) module = LoadLibraryW(L"WebView2Loader.dll");
        if (!module) return false;
        createEnv = reinterpret_cast<CreateEnvFn>(
            GetProcAddress(module, "CreateCoreWebView2EnvironmentWithOptions"));
        getVersion = reinterpret_cast<GetVersionFn>(
            GetProcAddress(module, "GetAvailableCoreWebView2BrowserVersionString"));
        return createEnv != nullptr;
    }
};

Loader g_loader;
HWND g_hwnd = nullptr;
ICoreWebView2Environment* g_env = nullptr;
ICoreWebView2Controller* g_controller = nullptr;
ICoreWebView2* g_webview = nullptr;
HINSTANCE g_instance = nullptr;
HostOptions g_options;
float g_scale = 1.0f;
float g_designW = 1200.0f;
float g_designH = 820.0f;
std::unique_ptr<Controller> g_controllerLogic;
bool g_captured = false;

// 页面报上来的"可拖动标题栏"区域（客户区像素，已按 DPI 缩放）。
// 无边框窗口没有系统标题栏，拖动只能靠 WM_NCHITTEST 返回 HTCAPTION，
// 而区域是页面布局决定的，所以由前端测量后回传，命中判定在主线程做。
std::vector<RECT> g_dragZones;
std::vector<RECT> g_noDragZones;

std::string ReadEmbeddedAsset(const std::wstring& name, bool* found);
std::string ReadDiskAsset(const std::wstring& name, bool* found);
std::string AssetBytes(const std::wstring& name, bool* found);
void StartWindowMove();
void StartWindowResize(int edge);
void ToggleMaximize();

// 页面把 .drag / .no-drag 元素的盒子（CSS px）发上来，换算成客户区像素保存。
// 拖动由系统接管（HTCAPTION），所以这里只负责几何，不管鼠标过程。
void UpdateDragZones(const std::string& payload) {
    nlohmann::json doc = nlohmann::json::parse(payload, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return;

    auto readList = [&doc](const char* key, std::vector<RECT>& out) {
        out.clear();
        if (!doc.contains(key) || !doc[key].is_array()) return;
        for (const auto& item : doc[key]) {
            if (!item.is_array() || item.size() < 4) continue;
            if (!item[0].is_number() || !item[1].is_number() ||
                !item[2].is_number() || !item[3].is_number()) {
                continue;
            }
            RECT rc{};
            rc.left = static_cast<LONG>(std::lround(item[0].get<double>() * g_scale));
            rc.top = static_cast<LONG>(std::lround(item[1].get<double>() * g_scale));
            rc.right = rc.left + static_cast<LONG>(std::lround(item[2].get<double>() * g_scale));
            rc.bottom = rc.top + static_cast<LONG>(std::lround(item[3].get<double>() * g_scale));
            if (rc.right > rc.left && rc.bottom > rc.top) out.push_back(rc);
        }
    };
    readList("drag", g_dragZones);
    readList("nodrag", g_noDragZones);
}

const wchar_t* MimeFor(const std::wstring& name) {
    if (name.size() >= 5 && name.compare(name.size() - 5, 5, L".html") == 0)
        return L"text/html; charset=utf-8";
    if (name.size() >= 4 && name.compare(name.size() - 4, 4, L".css") == 0)
        return L"text/css; charset=utf-8";
    if (name.size() >= 3 && name.compare(name.size() - 3, 3, L".js") == 0)
        return L"application/javascript; charset=utf-8";
    if (name.size() >= 5 && name.compare(name.size() - 5, 5, L".json") == 0)
        return L"application/json; charset=utf-8";
    if (name.size() >= 4 && name.compare(name.size() - 4, 4, L".svg") == 0)
        return L"image/svg+xml";
    if (name.size() >= 4 && name.compare(name.size() - 4, 4, L".png") == 0) return L"image/png";
    return L"application/octet-stream";
}

// ---------- 资源读取 ----------
std::string ReadDiskAsset(const std::wstring& name, bool* found) {
    *found = false;
    wchar_t exeDir[MAX_PATH] = {0};
    GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
    if (wchar_t* slash = wcsrchr(exeDir, L'\\')) *slash = L'\0';
    std::wstring path = std::wstring(exeDir) + L"\\web\\" + name;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    GetFileSizeEx(file, &size);
    std::string data(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    if (!data.empty()) {
        ReadFile(file, &data[0], static_cast<DWORD>(data.size()), &read, nullptr);
        data.resize(read);
    }
    CloseHandle(file);
    *found = true;
    return data;
}

// 资源 ID 与 res/web.rc 一一对应
int ResourceId(const std::wstring& name) {
    if (name == L"index.html") return 101;
    if (name == L"app.css") return 102;
    if (name == L"app.js") return 103;
    return 0;
}

std::string ReadEmbeddedAsset(const std::wstring& name, bool* found) {
    *found = false;
    const int id = ResourceId(name);
    if (id == 0) return {};
    HRSRC res = FindResourceW(g_instance, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!res) return {};
    HGLOBAL handle = LoadResource(g_instance, res);
    if (!handle) return {};
    const void* data = LockResource(handle);
    const DWORD size = SizeofResource(g_instance, res);
    if (!data || size == 0) return {};
    *found = true;
    return std::string(static_cast<const char*>(data), size);
}

std::string AssetBytes(const std::wstring& name, bool* found) {
    if (g_options.devWebRoot) {
        std::string disk = ReadDiskAsset(name, found);
        if (*found) return disk;
    }
    std::string embedded = ReadEmbeddedAsset(name, found);
    if (*found) return embedded;
    return {};
}

// ---------- 截图（走 DevTools 协议，拿到真实合成像素）----------
bool SaveBase64Png(const std::string& base64, const std::wstring& path) {
    static const int8_t table[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1};

    std::vector<uint8_t> out;
    out.reserve(base64.size() * 3 / 4 + 4);
    uint32_t buffer = 0;
    int bits = 0;
    for (char ch : base64) {
        const int8_t value = table[static_cast<uint8_t>(ch)];
        if (value < 0) continue;
        buffer = (buffer << 6) | static_cast<uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((buffer >> bits) & 0xFF));
        }
    }
    if (out.empty()) return false;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    WriteFile(file, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
    CloseHandle(file);
    return true;
}

struct ShotHandler : ComCallback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler> {
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT, LPCWSTR jsonResult) override {
        if (jsonResult) {
            nlohmann::json doc = nlohmann::json::parse(
                biliwin::WideToUtf8(jsonResult), nullptr, false);
            if (!doc.is_discarded() && doc.contains("data")) {
                SaveBase64Png(doc["data"].get<std::string>(), g_options.shotPath);
            }
        }
        g_captured = true;
        PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
        return S_OK;
    }
};

struct NavHandler : ComCallback<ICoreWebView2NavigationCompletedEventHandler> {
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*) override {
        if (!g_options.evalJs.empty()) {
            g_webview->ExecuteScript(g_options.evalJs.c_str(), nullptr);
        }
        if (g_options.screenshot && !g_captured) {
            SetTimer(g_hwnd, 0x51, g_options.shotDelayMs, nullptr);
        }
        return S_OK;
    }
};

struct MsgHandler : ComCallback<ICoreWebView2WebMessageReceivedEventHandler> {
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*,
                                     ICoreWebView2WebMessageReceivedEventArgs* args) override {
        LPWSTR json = nullptr;
        if (SUCCEEDED(args->get_WebMessageAsJson(&json)) && json) {
            std::string text = biliwin::WideToUtf8(json);
            CoTaskMemFree(json);
            // 窗口控制由宿主直接处理，其余交给业务控制器。
            // 注意 dragStart / resizeStart 必须先于通用的 "window." 分支判断，
            // 否则会被 window.min/max/close 那段吞掉。
            if (text.find("\"window.dragStart\"") != std::string::npos) {
                // 页面的 mousedown 回调里发的，此刻左键还按着，正好进系统移动循环
                PostMessageW(g_hwnd, WM_APP_WINDOW_GESTURE, HTCAPTION, 0);
            } else if (text.find("\"window.resizeStart\"") != std::string::npos) {
                int edge = HTBOTTOMRIGHT;
                if (text.find("bottomright") != std::string::npos) edge = HTBOTTOMRIGHT;
                else if (text.find("bottomleft") != std::string::npos) edge = HTBOTTOMLEFT;
                else if (text.find("topright") != std::string::npos) edge = HTTOPRIGHT;
                else if (text.find("topleft") != std::string::npos) edge = HTTOPLEFT;
                else if (text.find("left") != std::string::npos) edge = HTLEFT;
                else if (text.find("right") != std::string::npos) edge = HTRIGHT;
                else if (text.find("top") != std::string::npos) edge = HTTOP;
                else if (text.find("bottom") != std::string::npos) edge = HTBOTTOM;
                PostMessageW(g_hwnd, WM_APP_WINDOW_GESTURE, static_cast<WPARAM>(edge), 0);
            } else if (text.find("\"window.") != std::string::npos) {
                if (text.find("window.min") != std::string::npos) {
                    ShowWindow(g_hwnd, SW_MINIMIZE);
                } else if (text.find("window.max") != std::string::npos) {
                    ShowWindow(g_hwnd, IsZoomed(g_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
                } else if (text.find("window.close") != std::string::npos) {
                    PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
                }
            } else if (text.find("\"ui.dragRects\"") != std::string::npos) {
                UpdateDragZones(text);
            } else if (g_controllerLogic) {
                g_controllerLogic->HandleMessage(text);
            }
        }
        return S_OK;
    }
};

struct ResHandler : ComCallback<ICoreWebView2WebResourceRequestedEventHandler> {
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*,
                                     ICoreWebView2WebResourceRequestedEventArgs* args) override {
        ICoreWebView2WebResourceRequest* request = nullptr;
        if (FAILED(args->get_Request(&request)) || !request) return S_OK;

        LPWSTR uri = nullptr;
        std::wstring name = L"index.html";
        if (SUCCEEDED(request->get_Uri(&uri)) && uri) {
            std::wstring url(uri);
            CoTaskMemFree(uri);
            const size_t scheme = url.find(L"://");
            size_t start = scheme == std::wstring::npos ? 0 : scheme + 3;
            const size_t slash = url.find(L'/', start);
            std::wstring path = slash == std::wstring::npos ? L"/" : url.substr(slash);
            const size_t query = path.find(L'?');
            if (query != std::wstring::npos) path = path.substr(0, query);
            if (path.size() <= 1) {
                name = L"index.html";
            } else {
                name = path.substr(1);
                for (auto& ch : name) if (ch == L'/') ch = L'_';
            }
        }

        bool found = false;
        std::string bytes = AssetBytes(name, &found);
        if (!found) {
            ICoreWebView2WebResourceResponse* missing = nullptr;
            if (g_env && SUCCEEDED(g_env->CreateWebResourceResponse(
                    nullptr, 404, L"Not Found", L"", &missing)) && missing) {
                args->put_Response(missing);
                missing->Release();
            }
        } else {
            HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
            if (memory) {
                void* target = GlobalLock(memory);
                memcpy(target, bytes.data(), bytes.size());
                GlobalUnlock(memory);
                IStream* stream = nullptr;
                if (SUCCEEDED(CreateStreamOnHGlobal(memory, TRUE, &stream)) && stream) {
                    LARGE_INTEGER zero{};
                    stream->Seek(zero, STREAM_SEEK_SET, nullptr);
                    std::wstring headers = std::wstring(L"Content-Type: ") + MimeFor(name) +
                                           L"\r\nCache-Control: no-store\r\n";
                    ICoreWebView2WebResourceResponse* response = nullptr;
                    if (g_env && SUCCEEDED(g_env->CreateWebResourceResponse(
                            stream, 200, L"OK", headers.c_str(), &response)) && response) {
                        args->put_Response(response);
                        response->Release();
                    }
                    stream->Release();
                } else {
                    GlobalFree(memory);
                }
            }
        }
        request->Release();
        return S_OK;
    }
};

struct ControllerHandler : ComCallback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler> {    HRESULT STDMETHODCALLTYPE Invoke(HRESULT, ICoreWebView2Controller* controller) override {
        if (!controller) return S_OK;
        g_controller = controller;
        g_controller->AddRef();
        if (FAILED(controller->get_CoreWebView2(&g_webview)) || !g_webview) return S_OK;

        RECT client{};
        GetClientRect(g_hwnd, &client);
        controller->put_Bounds(client);
        controller->put_IsVisible(TRUE);

        ICoreWebView2Settings* settings = nullptr;
        if (SUCCEEDED(g_webview->get_Settings(&settings)) && settings) {
            settings->put_AreDefaultContextMenusEnabled(FALSE);
            settings->put_IsStatusBarEnabled(FALSE);
            settings->put_AreDevToolsEnabled(TRUE);
            settings->put_IsZoomControlEnabled(FALSE);
            settings->Release();
        }

        g_webview->AddWebResourceRequestedFilter(L"https://biliwin.local/*",
                                                 COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
        EventRegistrationToken token{};
        auto* resources = new ResHandler();
        g_webview->add_WebResourceRequested(resources, &token);
        resources->Release();

        auto* messages = new MsgHandler();
        g_webview->add_WebMessageReceived(messages, &token);
        messages->Release();

        auto* nav = new NavHandler();
        g_webview->add_NavigationCompleted(nav, &token);
        nav->Release();

        std::wstring target = kHostUrl;
        if (!g_options.startPage.empty()) target += L"#" + g_options.startPage;
        g_webview->Navigate(target.c_str());
        SetFocus(g_hwnd);
        return S_OK;
    }
};

struct EnvHandler : ComCallback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler> {
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Environment* environment) override {
        if (FAILED(result) || !environment) {
            MessageBoxW(g_hwnd, L"WebView2 环境创建失败。请确认已安装 Microsoft Edge WebView2 运行时。",
                        L"BiliWinCpp", MB_ICONERROR);
            PostQuitMessage(1);
            return S_OK;
        }
        g_env = environment;
        g_env->AddRef();
        auto* handler = new ControllerHandler();
        g_env->CreateCoreWebView2Controller(g_hwnd, handler);
        handler->Release();
        return S_OK;
    }
};

// ---------- 窗口外壳 ----------
// 从内嵌的 RT_GROUP_ICON（ID 1）里按像素尺寸挑一张，拿不到就返回 nullptr，
// 调用方回退到系统默认图标，保证任何情况下窗口都有图标。
HICON LoadAppIcon(HINSTANCE instance, int cx, int cy) {
    HICON icon = nullptr;
    if (cx > 0 && cy > 0) {
        icon = static_cast<HICON>(
            LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, cx, cy, LR_SHARED));
    }
    if (!icon) {
        // 传 0 尺寸 + LR_DEFAULTSIZE 让系统按当前 DPI 的"大图标"尺寸自己挑
        icon = static_cast<HICON>(
            LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0,
                       LR_DEFAULTSIZE | LR_SHARED));
    }
    return icon;
}

void ApplyDwm(HWND hwnd) {
    // 保留系统投影（1px 边框扩展），同时让客户区自绘
    MARGINS margins = {1, 1, 1, 1};
    DwmExtendFrameIntoClientArea(hwnd, &margins);
    // Win11 圆角（attr 33），旧系统会失败，忽略即可
    const DWORD preference = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, 33, &preference, sizeof(preference));
    const BOOL darkMode = FALSE;
    DwmSetWindowAttribute(hwnd, 20, &darkMode, sizeof(darkMode));
}

void UpdateScale(HWND hwnd) {
    UINT dpi = 96;
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    typedef UINT(WINAPI* GetDpiForWindowFn)(HWND);
    auto getDpi = reinterpret_cast<GetDpiForWindowFn>(
        GetProcAddress(user32, "GetDpiForWindow"));
    if (getDpi) dpi = getDpi(hwnd);
    g_scale = static_cast<float>(dpi) / 96.0f;
    if (g_controller) {
        // PerMonitorV2 下 WebView2 会自动跟随窗口 DPI 调整栅格化比例，
        // 这里只需要同步客户区像素尺寸。
        RECT client{};
        GetClientRect(hwnd, &client);
        g_controller->put_Bounds(client);
    }
}

// 这个屏幕点是否落在页面标记的 .drag 区域里（.no-drag 优先，让按钮可点）。
// 父窗口和 WebView2 子窗口都用它，保证两侧判定一致。
bool HitDragZone(HWND hwnd, POINT screen) {
    POINT client = screen;
    ScreenToClient(hwnd, &client);
    for (const RECT& r : g_noDragZones) {
        if (PtInRect(&r, client)) return false;
    }
    for (const RECT& r : g_dragZones) {
        if (PtInRect(&r, client)) return true;
    }
    if (!g_dragZones.empty()) return false;
    // 页面还没上报时的兜底：顶部 48 DIP 横条可拖，右侧 320 DIP 留给窗口按钮
    RECT area{};
    GetClientRect(hwnd, &area);
    const int barH = static_cast<int>(48 * g_scale);
    const int reserved = static_cast<int>(320 * g_scale);
    return client.y >= 0 && client.y < barH && client.x >= 0 &&
           client.x < area.right - reserved;
}

LRESULT HitTest(HWND hwnd, POINT screen) {
    RECT window{};
    GetWindowRect(hwnd, &window);
    const int border = static_cast<int>(8 * g_scale);
    const bool zoomed = IsZoomed(hwnd) != FALSE;

    const bool left = screen.x < window.left + border;
    const bool right = screen.x >= window.right - border;
    const bool top = screen.y < window.top + border;
    const bool bottom = screen.y >= window.bottom - border;

    if (!zoomed) {
        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
    }
    // 拖动区：无边框窗口没有系统标题栏，只有 WM_NCHITTEST 返回 HTCAPTION
    // 系统才会接管拖动（顺带双击最大化、拖到屏幕边缘贴靠）。
    if (HitDragZone(hwnd, screen)) return HTCAPTION;
    return HTCLIENT;
}

// ---------- 拖动 / 缩放：交回系统 ----------
// 为什么不能靠 WM_NCHITTEST：WebView2 的渲染窗口是别的线程创建的一串嵌套子窗口
// （Chrome_WidgetWin_0 -> _1 -> Chrome_RenderWidgetHostHWND -> Intermediate D3D Window），
// 鼠标命中的是最里层，父窗口的 WM_NCHITTEST 根本轮不到。
// 于是改成：页面在 .drag 区域 / 窗口边缘按下鼠标时发一条消息过来，宿主把
// “用户按住了标题栏 / 边框”这件事原样交给系统。拖动、贴靠预览（Aero Snap 的
// 缩略选择窗）、双击最大化、多显示器换位、边缘缩放，全部复用系统实现——
// 宿主不读光标、不 SetCapture、不 SetWindowPos，绝不碰用户的鼠标。

void StartWindowMove() {
    POINT cursor{};
    GetCursorPos(&cursor);
    ReleaseCapture();
    // WM_NCLBUTTONDOWN + HTCAPTION 是 DefWindowProc 进入系统移动循环的入口。
    // SendMessage 会一直阻塞在它内部的模态循环里，直到用户抬起左键；
    // 期间窗口的位移、贴靠预览、键盘微调都由系统负责。
    SendMessageW(g_hwnd, WM_NCLBUTTONDOWN, HTCAPTION,
                 MAKELPARAM(static_cast<short>(cursor.x), static_cast<short>(cursor.y)));
}

void StartWindowResize(int edge) {
    if (IsZoomed(g_hwnd)) return;   // 最大化状态没有可缩放的边框
    POINT cursor{};
    GetCursorPos(&cursor);
    ReleaseCapture();
    SendMessageW(g_hwnd, WM_NCLBUTTONDOWN, static_cast<WPARAM>(edge),
                 MAKELPARAM(static_cast<short>(cursor.x), static_cast<short>(cursor.y)));
}

void ToggleMaximize() {
    ShowWindow(g_hwnd, IsZoomed(g_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_NCCALCSIZE:
        if (wParam == TRUE) {
            if (IsZoomed(hwnd)) {
                auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                const int frame = GetSystemMetrics(SM_CXSIZEFRAME) +
                                  GetSystemMetrics(SM_CXPADDEDBORDER);
                params->rgrc[0].left += frame;
                params->rgrc[0].right -= frame;
                params->rgrc[0].top += frame;
                params->rgrc[0].bottom -= frame;
            }
            return 0;
        }
        break;
    case WM_NCHITTEST: {
        POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        return HitTest(hwnd, p);
    }
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        info->ptMinTrackSize.x = static_cast<LONG>(1000 * g_scale);
        info->ptMinTrackSize.y = static_cast<LONG>(700 * g_scale);
        return 0;
    }
    case WM_SIZE:
        if (g_controller && wParam != SIZE_MINIMIZED) {
            RECT client{};
            GetClientRect(hwnd, &client);
            g_controller->put_Bounds(client);
        }
        return 0;
    case WM_DPICHANGED: {
        // 系统建议矩形按"物理尺寸不变"计算，会让内容被二次缩放；
        // 这里始终以设计 DIP 尺寸换算像素，保证 1 DIP 恒等于 1/96 英寸。
        auto* suggested = reinterpret_cast<RECT*>(lParam);
        UpdateScale(hwnd);
        RECT work{0, 0, 0, 0};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        int w = static_cast<int>(g_designW * g_scale);
        int h = static_cast<int>(g_designH * g_scale);
        w = std::min<int>(w, static_cast<int>((work.right - work.left) * 0.94f));
        h = std::min<int>(h, static_cast<int>((work.bottom - work.top) * 0.94f));
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, w, h,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        nlohmann::json event{{"ev", "dpi"}, {"scale", g_scale}};
        EmitToJs(event.dump());
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER:
        if (wParam == 0x51) {
            KillTimer(hwnd, 0x51);
            if (g_webview) {
                auto* handler = new ShotHandler();
                g_webview->CallDevToolsProtocolMethod(
                    L"Page.captureScreenshot",
                    L"{\"format\":\"png\",\"captureBeyondViewport\":false}",
                    handler);
                handler->Release();
            }
        }
        return 0;
    case WM_APP_EMIT: {
        auto* payload = reinterpret_cast<std::string*>(lParam);
        if (payload) {
            if (g_webview) {
                g_webview->PostWebMessageAsJson(biliwin::Utf8ToWide(*payload).c_str());
            }
            delete payload;
        }
        return 0;
    }
    case WM_APP_WINDOW_GESTURE: {
        const int code = static_cast<int>(wParam);
        if (code == HTCAPTION) {
            StartWindowMove();
        } else {
            StartWindowResize(code);
        }
        return 0;
    }
    case WM_APP_INVOKE: {
        auto* action = reinterpret_cast<std::function<void()>*>(lParam);
        if (action) {
            (*action)();
            delete action;
        }
        return 0;
    }
    case WM_CLOSE:
        if (g_controllerLogic) g_controllerLogic->Shutdown();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (g_webview) { g_webview->Release(); g_webview = nullptr; }
        if (g_controller) { g_controller->Release(); g_controller = nullptr; }
        if (g_env) { g_env->Release(); g_env = nullptr; }
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool CreateHostWindow(HINSTANCE instance, int showCommand) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(244, 245, 247));
    wc.lpszClassName = kClassName;
    // 图标资源 ID 是 1（见 res/web.rc）。用 LoadImage 而不是 LoadIcon，
    // 这样才能按系统当前图标尺寸从多档 ico 里挑到对应那一张，任务栏和
    // 标题栏（Alt+Tab、任务视图）都不会拿到缩放模糊的位图。
    wc.hIcon = LoadAppIcon(instance, 0, 0);  // 0/0 = 系统大图标尺寸
    wc.hIconSm = LoadAppIcon(instance, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));
    if (!wc.hIcon) wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    if (!wc.hIconSm) wc.hIconSm = wc.hIcon;
    if (!RegisterClassExW(&wc)) return false;

    const DWORD style = WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX |
                        WS_CLIPCHILDREN;

    // 先用系统 DPI 估算首帧像素尺寸，创建后 WM_DPICHANGED 会按目标显示器修正
    typedef UINT(WINAPI* GetDpiForSystemFn)();
    auto getDpiForSystem = reinterpret_cast<GetDpiForSystemFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForSystem"));
    if (getDpiForSystem) g_scale = static_cast<float>(getDpiForSystem()) / 96.0f;

    RECT work{0, 0, 0, 0};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int w = static_cast<int>(g_designW * g_scale);
    int h = static_cast<int>(g_designH * g_scale);
    w = std::min<int>(w, static_cast<int>((work.right - work.left) * 0.94f));
    h = std::min<int>(h, static_cast<int>((work.bottom - work.top) * 0.94f));
    const int x = work.left + ((work.right - work.left) - w) / 2;
    const int y = work.top + ((work.bottom - work.top) - h) / 2;

    g_hwnd = CreateWindowExW(0, kClassName, L"BiliWinCpp", style, x, y, w, h,
                             nullptr, nullptr, instance, nullptr);
    if (!g_hwnd) return false;

    // 无边框（WS_POPUP + 自绘标题栏）窗口不会自动带图标，
    // 任务栏、Alt+Tab、任务视图要靠 WM_SETICON 显式指定，缺了就是空白方块。
    const int cxSm = GetSystemMetrics(SM_CXSMICON);
    const int cySm = GetSystemMetrics(SM_CYSMICON);
    if (HICON big = LoadAppIcon(instance, 0, 0)) {
        SendMessageW(g_hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big));
    }
    if (HICON small = LoadAppIcon(instance, cxSm, cySm)) {
        SendMessageW(g_hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(small));
        SendMessageW(g_hwnd, WM_SETICON, ICON_SMALL2, reinterpret_cast<LPARAM>(small));
    }

    ApplyDwm(g_hwnd);
    ShowWindow(g_hwnd, showCommand);
    UpdateWindow(g_hwnd);
    UpdateScale(g_hwnd);
    return true;
}

void EnablePerMonitorDpi() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    typedef BOOL(WINAPI* SetCtxFn)(void*);
    auto setContext = reinterpret_cast<SetCtxFn>(
        GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
    if (setContext) {
        // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 == (HANDLE)-4
        if (setContext(reinterpret_cast<void*>(-4))) return;
    }
    typedef BOOL(WINAPI* SetOldFn)(void*);
    auto setOld = reinterpret_cast<SetOldFn>(
        GetProcAddress(GetModuleHandleW(L"shcore.dll"), "SetProcessDpiAwareness"));
    if (!setOld) {
        HMODULE shcore = LoadLibraryW(L"shcore.dll");
        if (shcore) setOld = reinterpret_cast<SetOldFn>(GetProcAddress(shcore, "SetProcessDpiAwareness"));
    }
    if (setOld) setOld(reinterpret_cast<void*>(2)); // PROCESS_PER_MONITOR_DPI_AWARE
}

} // namespace

// ---------- 对外接口 ----------
void EmitToJs(const std::string& jsonUtf8) {
    if (!g_hwnd) return;
    auto* payload = new std::string(jsonUtf8);
    if (!PostMessageW(g_hwnd, WM_APP_EMIT, 0, reinterpret_cast<LPARAM>(payload))) {
        delete payload;
    }
}

void InvokeOnUiThread(std::function<void()> action) {
    if (!g_hwnd) return;
    auto* payload = new std::function<void()>(std::move(action));
    if (!PostMessageW(g_hwnd, WM_APP_INVOKE, 0, reinterpret_cast<LPARAM>(payload))) {
        delete payload;
    }
}

int Run(HINSTANCE instance, const HostOptions& options) {
    g_instance = instance;
    g_options = options;
    if (options.width > 0) g_designW = options.width;
    if (options.height > 0) g_designH = options.height;

    EnablePerMonitorDpi();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    if (!CreateHostWindow(instance, options.screenshot ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL)) {
        MessageBoxW(nullptr, L"窗口创建失败", L"BiliWinCpp", MB_ICONERROR);
        return 1;
    }

    g_controllerLogic.reset(new Controller());

    if (!g_loader.Load()) {
        MessageBoxW(g_hwnd,
                    L"WebView2 引导库初始化失败。\n\n"
                    L"程序已内嵌 WebView2Loader，若仍出现此提示，通常是缺少 "
                    L"Microsoft Edge WebView2 运行时（Windows 11 自带，"
                    L"Windows 10 可安装后重试）。",
                    L"BiliWinCpp", MB_ICONERROR);
        return 1;
    }

    wchar_t appData[MAX_PATH] = {0};
    std::wstring userData;
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, appData))) {
        userData = std::wstring(appData) + L"\\BiliWinCpp\\WebView2";
        SHCreateDirectoryExW(nullptr, userData.c_str(), nullptr);
    }

    auto* envHandler = new EnvHandler();
    HRESULT hr = g_loader.createEnv(nullptr, userData.empty() ? nullptr : userData.c_str(),
                                    nullptr, envHandler);
    envHandler->Release();
    if (FAILED(hr)) {
        MessageBoxW(g_hwnd, L"WebView2 初始化失败（缺少运行时？）", L"BiliWinCpp", MB_ICONERROR);
        return 1;
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_controllerLogic.reset();
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}

} // namespace app
