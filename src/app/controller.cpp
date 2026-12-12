// controller.cpp - 前端命令 -> 下载内核 -> 事件回推
#include "controller.h"

#include "host.h"

#include "../bili.h"
#include "../util.h"

extern "C" {
#include "../qrcodegen.h"
}

#include <windows.h>
#include <shellapi.h>
#include <knownfolders.h>
#include <shlobj.h>

#include <nlohmann/json.hpp>

#include <cstdio>
#include <cstring>
#include <chrono>
#include <memory>
#include <set>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

using nlohmann::json;

namespace app {
namespace {

void Emit(const json& payload) {
    EmitToJs(payload.dump());
}

std::string Base64(const std::vector<uint8_t>& bytes) {
    static const char* table =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    size_t i = 0;
    while (i + 2 < bytes.size()) {
        const uint32_t triple = (static_cast<uint32_t>(bytes[i]) << 16) |
                                (static_cast<uint32_t>(bytes[i + 1]) << 8) |
                                static_cast<uint32_t>(bytes[i + 2]);
        out.push_back(table[(triple >> 18) & 0x3F]);
        out.push_back(table[(triple >> 12) & 0x3F]);
        out.push_back(table[(triple >> 6) & 0x3F]);
        out.push_back(table[triple & 0x3F]);
        i += 3;
    }
    if (i + 1 == bytes.size()) {
        const uint32_t triple = static_cast<uint32_t>(bytes[i]) << 16;
        out.push_back(table[(triple >> 18) & 0x3F]);
        out.push_back(table[(triple >> 12) & 0x3F]);
        out.push_back('=');
        out.push_back('=');
    } else if (i + 2 == bytes.size()) {
        const uint32_t triple = (static_cast<uint32_t>(bytes[i]) << 16) |
                                (static_cast<uint32_t>(bytes[i + 1]) << 8);
        out.push_back(table[(triple >> 18) & 0x3F]);
        out.push_back(table[(triple >> 12) & 0x3F]);
        out.push_back(table[(triple >> 6) & 0x3F]);
        out.push_back('=');
    }
    return out;
}

void Log(const std::wstring& line) {
    Emit({{"ev", "log"}, {"text", biliwin::WideToUtf8(line)}});
}

} // namespace

Controller::Controller() {
    LoadConfig();
    Bootstrap();
}

Controller::~Controller() {
    Shutdown();
}

std::wstring Controller::ConfigPath() const {
    PWSTR known = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &known))) {
        return L"";
    }
    std::wstring folder = std::wstring(known) + L"\\BiliWinCpp";
    CoTaskMemFree(known);
    if (GetFileAttributesW(folder.c_str()) == INVALID_FILE_ATTRIBUTES) {
        SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
    }
    return folder + L"\\config.ini";
}

void Controller::LoadConfig() {
    const std::wstring path = ConfigPath();
    if (path.empty()) {
        directory_ = biliwin::DefaultDownloadDir();
        return;
    }
    wchar_t buffer[4096] = {0};
    GetPrivateProfileStringW(L"account", L"cookie", L"", buffer, 4096, path.c_str());
    cookie_ = biliwin::WideToUtf8(buffer);
    buffer[0] = L'\0';
    GetPrivateProfileStringW(L"storage", L"directory", L"", buffer, 4096, path.c_str());
    directory_ = buffer[0] ? std::wstring(buffer) : std::wstring();
    // 配置里记录的目录可能已被删除、所在盘符已卸载，或重装到了只读目录：
    // 只要不可写就回退默认目录，避免下载到一半才报错
    if (directory_.empty() || !biliwin::DirWritable(directory_)) {
        directory_ = biliwin::DefaultDownloadDir();
    }
}

void Controller::SaveConfig() const {
    const std::wstring path = ConfigPath();
    if (path.empty()) return;
    WritePrivateProfileStringW(L"account", L"cookie",
                               biliwin::Utf8ToWide(cookie_).c_str(), path.c_str());
    WritePrivateProfileStringW(L"storage", L"directory", directory_.c_str(), path.c_str());
}

std::string Controller::CurrentCookie() const {
    std::lock_guard<std::mutex> guard(mutex_);
    return cookie_;
}

void Controller::Bootstrap() {
    std::wstring ffmpeg;
    const bool hasFfmpeg = biliwin::FindFfmpeg(ffmpeg);
    std::string cookie;
    std::wstring dir;
    {
        std::lock_guard<std::mutex> guard(mutex_);
        cookie = cookie_;
        dir = directory_;
    }
    Emit({{"ev", "boot"},
          {"cookie", cookie},
          {"directory", biliwin::WideToUtf8(dir)},
          {"logged", !cookie.empty()},
          {"ffmpeg", hasFfmpeg},
          {"ffmpegPath", biliwin::WideToUtf8(ffmpeg)},
          {"version", "2.1.0"},
          {"engine", "WebView2 + DirectWrite"}});
}

void Controller::StartWorker(std::function<void()> fn) {
    std::lock_guard<std::mutex> guard(mutex_);
    if (shuttingDown_) return;
    workers_.emplace_back(std::move(fn));
}

void Controller::HandleMessage(const std::string& jsonText) {
    json message = json::parse(jsonText, nullptr, false);
    if (message.is_discarded() || !message.contains("cmd")) return;
    const std::string cmd = message.value("cmd", std::string());

    if (cmd == "search") {
        OnSearch(message.value("keyword", std::string()), message.value("page", 1));
    } else if (cmd == "parse") {
        OnParse(message.value("input", std::string()), message.value("autostart", false));
    } else if (cmd == "qualities") {
        OnQualities(message.value("cid", std::string()));
    } else if (cmd == "download") {
        OnDownload(message.value("pageIndex", 0), message.value("qn", 64),
                   message.value("mode", std::string("muxed")),
                   message.value("dir", std::string()));
    } else if (cmd == "stop") {
        OnStop();
    } else if (cmd == "login.start") {
        OnLoginStart();
    } else if (cmd == "login.cancel") {
        OnLoginCancel();
    } else if (cmd == "settings.save") {
        OnSaveSettings(message.value("cookie", std::string()),
                       message.value("dir", std::string()));
    } else if (cmd == "settings.browse") {
        OnBrowseFolder();
    } else if (cmd == "shell.openFolder") {
        OnOpenFolder(message.value("path", std::string()));
    } else if (cmd == "shell.openPath") {
        OnOpenUrl(message.value("path", std::string()));
    } else if (cmd == "shell.openUrl") {
        OnOpenUrl(message.value("url", std::string()));
    } else if (cmd == "cookie.clear") {
        OnClearCookie();
    } else if (cmd == "app.ready") {
        Bootstrap();
    }
}

void Controller::OnSearch(const std::string& keyword, int page) {
    if (biliwin::Trim(keyword).empty()) {
        Emit({{"ev", "search.err"}, {"message", "请输入搜索关键词"}});
        return;
    }
    const std::string cookie = CurrentCookie();
    cancel_ = false;
    Emit({{"ev", "search.start"}, {"page", page}});
    StartWorker([this, keyword, cookie, page]() {
        biliwin::BiliClient client;
        client.cookie = cookie;
        std::vector<biliwin::SearchItem> items;
        int totalPages = 0;
        const bool ok = client.search(keyword, items, &cancel_, page, &totalPages);
        if (!ok) {
            Emit({{"ev", "search.err"},
                  {"message", biliwin::WideToUtf8(biliwin::Utf8ToWide(client.lastError))}});
            return;
        }
        json list = json::array();
        for (const auto& item : items) {
            list.push_back({{"bvid", item.bvid},
                            {"title", item.title},
                            {"author", item.author},
                            {"cover", item.cover},
                            {"play", item.play},
                            {"danmaku", item.danmaku},
                            {"pubdate", item.pubdate},
                            {"seconds", item.duration},
                            {"duration", item.duration > 0 ? biliwin::WideToUtf8(biliwin::FormatDuration(item.duration)) : std::string()}});
        }
        Emit({{"ev", "search.ok"},
              {"items", list},
              {"page", page},
              {"totalPages", totalPages > 0 ? totalPages : 1}});
    });
}

void Controller::OnParse(const std::string& input, bool autostart) {
    const std::string trimmed = biliwin::Trim(input);
    if (trimmed.empty()) {
        Emit({{"ev", "parse.err"}, {"message", "请先粘贴视频链接或 BV 号"}});
        return;
    }
    const std::string cookie = CurrentCookie();
    cancel_ = false;
    Emit({{"ev", "parse.start"}});
    StartWorker([this, trimmed, cookie, autostart]() {
        biliwin::BiliClient client;
        client.cookie = cookie;
        biliwin::VideoInfo info;
        if (!client.getVideoInfo(trimmed, info, &cancel_)) {
            Emit({{"ev", "parse.err"}, {"message", client.lastError}});
            return;
        }
        {
            std::lock_guard<std::mutex> guard(mutex_);
            video_ = info;
            videoInput_ = trimmed;
        }
        json pages = json::array();
        for (const auto& page : info.pages) {
            pages.push_back({{"index", page.page},
                             {"cid", page.cid},
                             {"part", page.part},
                             {"duration", biliwin::WideToUtf8(biliwin::FormatDuration(page.duration))}});
        }
        Emit({{"ev", "parse.ok"},
              {"title", info.title},
              {"bvid", info.bvid},
              {"aid", info.aid},
              {"cover", info.cover},
              {"desc", info.desc},
              {"owner", info.owner},
              {"ownerFace", info.ownerFace},
              {"view", info.view},
              {"danmaku", info.danmaku},
              {"reply", info.reply},
              {"like", info.like},
              {"coin", info.coin},
              {"favorite", info.favorite},
              {"share", info.share},
              {"pubdate", info.pubdate},
              {"seconds", info.duration},
              {"duration", info.duration > 0 ? biliwin::WideToUtf8(biliwin::FormatDuration(info.duration)) : std::string()},
              {"pages", pages}});
        Log(L"已解析: " + biliwin::Utf8ToWide(info.title));
        if (autostart) {
            OnDownload(0, 64, "muxed", "");
        }
    });
}

void Controller::OnQualities(const std::string& cid) {
    biliwin::VideoInfo video;
    std::string target = cid;
    {
        std::lock_guard<std::mutex> guard(mutex_);
        video = video_;
        if (target.empty() && !video.pages.empty()) target = video.pages[0].cid;
    }
    if (target.empty()) {
        Emit({{"ev", "quality.err"}, {"message", "请先解析视频链接"}});
        return;
    }
    const std::string cookie = CurrentCookie();
    Emit({{"ev", "quality.start"}, {"cid", target}});
    StartWorker([this, video, target, cookie]() {
        biliwin::BiliClient client;
        client.cookie = cookie;
        biliwin::PlayInfo info;
        if (!client.getPlayInfo(video.bvid, video.aid, target, 127, info, &cancel_)) {
            Emit({{"ev", "quality.err"},
                  {"cid", target},
                  {"message", biliwin::WideToUtf8(biliwin::Utf8ToWide(client.lastError))}});
            return;
        }
        // qn 与画面高度的对照表（B 站清晰度编号）
        auto heightFor = [](int qn) -> int {
            switch (qn) {
                case 127: return 4320;
                case 126: case 125: return 1080;
                case 120: return 2160;
                case 116: case 112: case 80: return 1080;
                case 74: case 64: return 720;
                case 32: return 480;
                case 16: return 360;
                default: return 0;
            }
        };
        std::set<int> streamIds;
        int maxHeight = 0;
        for (const auto& stream : info.videos) {
            streamIds.insert(stream.id);
            if (stream.height > maxHeight) maxHeight = stream.height;
        }
        int maxQn = 0;
        json list = json::array();
        for (size_t i = 0; i < info.acceptQualities.size(); ++i) {
            const int qn = info.acceptQualities[i];
            const std::string label = i < info.acceptDescriptions.size()
                                          ? info.acceptDescriptions[i]
                                          : std::to_string(qn);
            const bool available = streamIds.count(qn) > 0;
            if (available && qn > maxQn) maxQn = qn;
            list.push_back({{"qn", qn},
                            {"label", label},
                            {"height", heightFor(qn)},
                            {"available", available}});
        }
        Emit({{"ev", "quality.ok"},
              {"cid", target},
              {"list", list},
              {"maxHeight", maxHeight},
              {"maxQn", maxQn},
              {"logged", !cookie.empty()}});
    });
}

void Controller::OnDownload(int pageIndex, int qn, const std::string& mode, const std::string& dir) {
    biliwin::VideoInfo video;
    {
        std::lock_guard<std::mutex> guard(mutex_);
        video = video_;
        if (downloading_) {
            Emit({{"ev", "download.err"}, {"message", "已有下载任务在进行"}});
            return;
        }
    }
    if (video.pages.empty()) {
        Emit({{"ev", "download.err"}, {"message", "请先解析视频链接"}});
        return;
    }
    if (pageIndex < 0 || pageIndex >= static_cast<int>(video.pages.size())) pageIndex = 0;

    biliwin::DownloadOptions options;
    options.bvid = video.bvid;
    options.aid = video.aid;
    options.cid = video.pages[pageIndex].cid;
    options.title = video.pages.size() > 1 ? video.pages[pageIndex].part : video.title;
    if (options.title.empty()) options.title = video.title;
    options.qn = qn;
    options.mode = mode == "audio" ? biliwin::DownloadMode::AudioOnly
                 : mode == "video" ? biliwin::DownloadMode::VideoOnly
                                   : biliwin::DownloadMode::Muxed;
    options.threads = 4;
    options.cookie = CurrentCookie();
    {
        std::lock_guard<std::mutex> guard(mutex_);
        options.directory = dir.empty() ? directory_ : biliwin::Utf8ToWide(dir);
        if (options.directory.empty()) options.directory = biliwin::DefaultDownloadDir();
    }
    // 目标目录若已失效（被删除或不可写）就切回默认目录，保证下载能开始
    if (!biliwin::DirWritable(options.directory)) {
        options.directory = biliwin::DefaultDownloadDir();
        std::lock_guard<std::mutex> guard(mutex_);
        directory_ = options.directory;
    }

    cancel_ = false;
    {
        std::lock_guard<std::mutex> guard(mutex_);
        downloading_ = true;
    }
    Emit({{"ev", "download.start"},
          {"title", options.title},
          {"mode", mode},
          {"qn", qn},
          {"pageIndex", pageIndex}});
    Log(L"开始下载: " + biliwin::Utf8ToWide(options.title));

    StartWorker([this, options, mode]() {
        struct Meter {
            std::mutex mutex;
            std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
            std::chrono::steady_clock::time_point lastEmit = std::chrono::steady_clock::now();
            uint64_t bytes = 0;
            double speed = 0.0;
            int lastPercent = -1;
        };
        auto meter = std::make_shared<Meter>();
        std::wstring outFile;
        const bool ok = biliwin::RunDownload(
            options, &cancel_,
            [meter](int percent, uint64_t done, uint64_t total) {
                double speed = 0.0;
                {
                    std::lock_guard<std::mutex> guard(meter->mutex);
                    const auto now = std::chrono::steady_clock::now();
                    // 限流：约 8 次/秒就够，避免高频消息压满界面线程
                    const auto sinceEmit = std::chrono::duration_cast<std::chrono::milliseconds>(
                                               now - meter->lastEmit).count();
                    if (sinceEmit < 120 && percent == meter->lastPercent && percent < 100) {
                        return;
                    }
                    meter->lastEmit = now;
                    meter->lastPercent = percent;
                    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                        now - meter->last).count();
                    if (ms >= 400) {
                        if (done >= meter->bytes) {
                            speed = static_cast<double>(done - meter->bytes) * 1000.0 /
                                    static_cast<double>(ms);
                        }
                        meter->speed = speed;
                        meter->bytes = done;
                        meter->last = now;
                    } else {
                        speed = meter->speed;
                    }
                }
                Emit({{"ev", "progress"},
                      {"percent", percent},
                      {"done", done},
                      {"total", total},
                      {"speed", static_cast<long long>(speed)}});
            },
            [](const std::wstring& line) { Log(line); },
            &outFile);
        {
            std::lock_guard<std::mutex> guard(mutex_);
            downloading_ = false;
        }
        Emit({{"ev", "download.done"},
              {"ok", ok},
              {"mode", mode},
              {"file", biliwin::WideToUtf8(outFile)},
              {"message", biliwin::WideToUtf8(ok ? L"下载完成" : L"下载失败或已取消")}});
    });
}

void Controller::OnStop() {
    cancel_ = true;
    Log(L"已请求停止当前任务");
    Emit({{"ev", "stopping"}});
}

void Controller::OnLoginStart() {
    loginCancel_ = false;
    Emit({{"ev", "qr.state"}, {"state", "loading"}, {"message", "正在获取二维码..."}});
    StartWorker([this]() {
        biliwin::BiliClient client;
        std::string url;
        std::string key;
        if (!client.qrGenerate(url, key, &loginCancel_)) {
            Emit({{"ev", "qr.state"}, {"state", "error"}, {"message", client.lastError}});
            return;
        }

        uint8_t qrcode[qrcodegen_BUFFER_LEN_MAX];
        uint8_t temp[qrcodegen_BUFFER_LEN_MAX];
        const bool encoded = qrcodegen_encodeText(
            url.c_str(), temp, qrcode, qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN,
            qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true);
        if (encoded) {
            const int size = qrcodegen_getSize(qrcode);
            std::vector<uint8_t> bits((static_cast<size_t>(size) * size + 7) / 8, 0);
            for (int y = 0; y < size; ++y) {
                for (int x = 0; x < size; ++x) {
                    if (qrcodegen_getModule(qrcode, x, y)) {
                        const int index = y * size + x;
                        bits[static_cast<size_t>(index) >> 3] |=
                            static_cast<uint8_t>(0x80u >> (index & 7));
                    }
                }
            }
            Emit({{"ev", "qr.show"},
                  {"url", url},
                  {"size", size},
                  {"bits", Base64(bits)}});
        }
        Emit({{"ev", "qr.state"}, {"state", "waiting"}, {"message", "请用哔哩哔哩手机客户端扫码"}});

        while (!loginCancel_) {
            Sleep(1500);
            if (loginCancel_) break;
            std::string cookies;
            const std::string state = client.qrPoll(key, cookies, &loginCancel_);
            if (state == "ok") {
                {
                    std::lock_guard<std::mutex> guard(mutex_);
                    cookie_ = cookies;
                }
                SaveConfig();
                Emit({{"ev", "qr.state"}, {"state", "ok"}, {"message", "登录成功，Cookie 已保存"}});
                Emit({{"ev", "auth"}, {"logged", true}, {"cookie", cookies}});
                Log(L"扫码登录成功，Cookie 已保存");
                break;
            }
            if (state == "scanned") {
                Emit({{"ev", "qr.state"}, {"state", "scanned"}, {"message", "已扫码，请在手机上确认"}});
            } else if (state == "expired") {
                Emit({{"ev", "qr.state"}, {"state", "expired"}, {"message", "二维码已过期，请刷新"}});
                break;
            }
        }
    });
}

void Controller::OnLoginCancel() {
    loginCancel_ = true;
}

void Controller::OnSaveSettings(const std::string& cookie, const std::string& dir) {
    {
        std::lock_guard<std::mutex> guard(mutex_);
        cookie_ = cookie;
        if (!dir.empty()) directory_ = biliwin::Utf8ToWide(dir);
        if (directory_.empty() || !biliwin::DirWritable(directory_)) {
            directory_ = biliwin::DefaultDownloadDir();
        }
    }
    SaveConfig();
    Emit({{"ev", "settings.saved"},
          {"logged", !cookie.empty()},
          {"cookie", cookie},
          {"directory", biliwin::WideToUtf8(directory_)}});
    Log(L"设置已保存");
}

void Controller::OnClearCookie() {
    {
        std::lock_guard<std::mutex> guard(mutex_);
        cookie_.clear();
    }
    SaveConfig();
    loginCancel_ = true;
    Emit({{"ev", "auth"}, {"logged", false}, {"cookie", ""}});
    Emit({{"ev", "settings.saved"}, {"logged", false}, {"cookie", ""},
          {"directory", biliwin::WideToUtf8(directory_)}});
    Log(L"已清除登录状态");
}

void Controller::OnBrowseFolder() {
    InvokeOnUiThread([this]() {
        BROWSEINFOW info{};
        wchar_t title[] = L"选择下载保存目录";
        info.lpszTitle = title;
        info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        LPITEMIDLIST idl = SHBrowseForFolderW(&info);
        if (!idl) return;
        wchar_t path[MAX_PATH] = {0};
        if (SHGetPathFromIDListW(idl, path)) {
            {
                std::lock_guard<std::mutex> guard(mutex_);
                directory_ = path;
            }
            SaveConfig();
            Emit({{"ev", "settings.dir"}, {"directory", biliwin::WideToUtf8(path)}});
        }
        CoTaskMemFree(idl);
    });
}

void Controller::OnOpenFolder(const std::string& path) {
    std::wstring target = path.empty() ? directory_ : biliwin::Utf8ToWide(path);
    if (target.empty()) return;
    SHCreateDirectoryExW(nullptr, target.c_str(), nullptr);
    ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void Controller::OnOpenUrl(const std::string& url) {
    if (url.empty()) return;
    ShellExecuteW(nullptr, L"open", biliwin::Utf8ToWide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void Controller::Shutdown() {
    {
        std::lock_guard<std::mutex> guard(mutex_);
        if (shuttingDown_) return;
        shuttingDown_ = true;
    }
    cancel_ = true;
    loginCancel_ = true;
    std::vector<std::thread> pending;
    {
        std::lock_guard<std::mutex> guard(mutex_);
        pending.swap(workers_);
    }
    for (auto& worker : pending) {
        if (worker.joinable()) worker.join();
    }
    SaveConfig();
}

} // namespace app
