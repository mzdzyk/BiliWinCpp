#include "util.h"

#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <vector>

namespace biliwin {

std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) {
        return L"";
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(),
                                         static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) {
        return L"";
    }
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        &out[0], size);
    return out;
}

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) {
        return "";
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(),
                                         static_cast<int>(text.size()), nullptr, 0,
                                         nullptr, nullptr);
    if (size <= 0) {
        return "";
    }
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        &out[0], size, nullptr, nullptr);
    return out;
}

std::string UrlEncode(const std::string& raw) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(raw.size() * 3);
    for (unsigned char ch : raw) {
        if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            out.push_back(static_cast<char>(ch));
        } else if (ch == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(hex[ch >> 4]);
            out.push_back(hex[ch & 0x0F]);
        }
    }
    return out;
}

std::string HtmlUnescape(std::string text) {
    const struct Replace { const char* from; const char* to; } table[] = {
        {"&amp;", "&"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&#39;", "'"},
        {"&lt;", "<"}, {"&gt;", ">"}, {"&nbsp;", " "}, {"&#32;", " "},
        {"&hellip;", "..."}, {"&mdash;", "-"}
    };
    for (const auto& item : table) {
        const std::string from(item.from);
        size_t pos = 0;
        while ((pos = text.find(from, pos)) != std::string::npos) {
            text.replace(pos, from.size(), item.to);
            pos += std::strlen(item.to);
        }
    }
    return text;
}

std::string StripHtmlTags(std::string text) {
    std::string out;
    out.reserve(text.size());
    bool inside = false;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '<') {
            inside = true;
            continue;
        }
        if (text[i] == '>' && inside) {
            inside = false;
            continue;
        }
        if (!inside) {
            out.push_back(text[i]);
        }
    }
    return HtmlUnescape(out);
}

std::string Trim(const std::string& text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return text.substr(begin, end - begin);
}

std::wstring SanitizeFileName(const std::wstring& name) {
    std::wstring out;
    out.reserve(name.size());
    for (wchar_t ch : name) {
        if (ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' ||
            ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' ||
            ch == L'|' || ch < 0x20) {
            out.push_back(L'_');
        } else {
            out.push_back(ch);
        }
    }
    out = Trim(WideToUtf8(out)).empty() ? L"bilibili_video" : out;
    if (out.size() > 110) {
        out.resize(110);
    }
    while (!out.empty() && (out.back() == L'.' || out.back() == L' ')) {
        out.pop_back();
    }
    return out.empty() ? L"bilibili_video" : out;
}

std::wstring GetExeDir() {
    wchar_t buffer[MAX_PATH] = {0};
    const DWORD len = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return L"C:\\";
    }
    std::wstring path(buffer, len);
    const size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(0, pos);
}

bool FindFfmpeg(std::wstring& outPath) {
    wchar_t found[MAX_PATH] = {0};
    const std::wstring local = GetExeDir() + L"\\ffmpeg.exe";
    if (GetFileAttributesW(local.c_str()) != INVALID_FILE_ATTRIBUTES) {
        outPath = local;
        return true;
    }
    // 安装版（MSIX / Program Files）的 exe 目录只读，允许把 ffmpeg 放到配置目录下
    PWSTR appData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appData))) {
        const std::wstring bundled = std::wstring(appData) + L"\\BiliWinCpp\\ffmpeg.exe";
        CoTaskMemFree(appData);
        if (GetFileAttributesW(bundled.c_str()) != INVALID_FILE_ATTRIBUTES) {
            outPath = bundled;
            return true;
        }
    }
    if (SearchPathW(nullptr, L"ffmpeg.exe", nullptr, MAX_PATH, found, nullptr) > 0) {
        outPath = found;
        return true;
    }
    return false;
}

std::wstring FormatBytes(uint64_t bytes) {
    static const wchar_t* units[] = {L"B", L"KB", L"MB", L"GB"};
    int unit = 0;
    double value = static_cast<double>(bytes);
    while (value >= 1024.0 && unit < 3) {
        value /= 1024.0;
        ++unit;
    }
    wchar_t buffer[64];
    swprintf(buffer, 64, L"%.1f %ls", value, units[unit]);
    return buffer;
}

// 目录是否可写（不存在则先尝试创建；同名文件占位也算不可用）
bool DirWritable(const std::wstring& dir) {
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    const DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) return false;
    const std::wstring probe = dir + L"\\.write-test";
    HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    CloseHandle(file);
    return true;
}

// 默认下载目录：便携部署用 exe 同目录 downloads；
// 安装部署（Program Files，或 MSIX 的 WindowsApps 只读）退回「视频」库下的 BiliWinCpp。
std::wstring DefaultDownloadDir() {
    const std::wstring portable = GetExeDir() + L"\\downloads";
    if (DirWritable(portable)) return portable;

    PWSTR known = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, KF_FLAG_CREATE, nullptr, &known))) {
        std::wstring dir = std::wstring(known) + L"\\BiliWinCpp";
        CoTaskMemFree(known);
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        return dir;
    }
    wchar_t profile[MAX_PATH] = {0};
    if (GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH) > 0) {
        std::wstring dir = std::wstring(profile) + L"\\Videos\\BiliWinCpp";
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        return dir;
    }
    return portable;
}

std::wstring FormatDuration(int seconds) {    if (seconds < 0) {
        seconds = 0;
    }
    const int h = seconds / 3600;
    const int m = (seconds % 3600) / 60;
    const int s = seconds % 60;
    wchar_t buffer[64];
    if (h > 0) {
        swprintf(buffer, 64, L"%d:%02d:%02d", h, m, s);
    } else {
        swprintf(buffer, 64, L"%02d:%02d", m, s);
    }
    return buffer;
}

} // namespace biliwin
