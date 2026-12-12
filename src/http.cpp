#include "http.h"

#include "util.h"

#include <windows.h>
#include <winhttp.h>
#include <shlobj.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#pragma comment(lib, "winhttp.lib")

namespace biliwin {
namespace {

struct HandleGuard {
    HINTERNET handle = nullptr;
    explicit HandleGuard(HINTERNET h = nullptr) : handle(h) {}
    ~HandleGuard() { if (handle) WinHttpCloseHandle(handle); }
    HandleGuard(const HandleGuard&) = delete;
    HandleGuard& operator=(const HandleGuard&) = delete;
};

std::wstring QueryHeader(HINTERNET request, DWORD what, const wchar_t* custom = nullptr) {
    DWORD length = 0;
    const wchar_t* name = custom ? custom : WINHTTP_HEADER_NAME_BY_INDEX;
    if (!WinHttpQueryHeaders(request, what, name, WINHTTP_NO_OUTPUT_BUFFER,
                             &length, WINHTTP_NO_HEADER_INDEX)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || length == 0) {
            return L"";
        }
    }
    if (length == 0) {
        return L"";
    }
    std::wstring buffer(static_cast<size_t>(length) / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(request, what, name, &buffer[0], &length,
                             WINHTTP_NO_HEADER_INDEX)) {
        return L"";
    }
    buffer.resize(static_cast<size_t>(length) / sizeof(wchar_t));
    while (!buffer.empty() && (buffer.back() == L'\0' || buffer.back() == L'\r' ||
                               buffer.back() == L'\n')) {
        buffer.pop_back();
    }
    return buffer;
}

std::string AbsoluteUrl(const std::string& location, const URL_COMPONENTSW& parts,
                        const std::string& original) {
    if (location.empty()) {
        return "";
    }
    if (location.rfind("http://", 0) == 0 || location.rfind("https://", 0) == 0) {
        return location;
    }
    std::string scheme = parts.nScheme == INTERNET_SCHEME_HTTPS ? "https" : "http";
    std::string host = WideToUtf8(std::wstring(parts.lpszHostName, parts.dwHostNameLength));
    std::string base = scheme + "://" + host;
    if (parts.nPort != INTERNET_DEFAULT_HTTP_PORT && parts.nPort != INTERNET_DEFAULT_HTTPS_PORT) {
        base += ":" + std::to_string(parts.nPort);
    }
    if (location[0] == '/') {
        return base + location;
    }
    const size_t slash = original.find_last_of('/');
    return slash == std::string::npos ? base + "/" + location
                                      : original.substr(0, slash + 1) + location;
}

uint64_t ParseTotalFromRange(const std::string& range) {
    const size_t slash = range.find('/');
    if (slash == std::string::npos) {
        return 0;
    }
    return strtoull(range.c_str() + slash + 1, nullptr, 10);
}

void EnsureParentDirectory(const std::wstring& path) {
    const size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) {
        return;
    }
    const std::wstring parent = path.substr(0, pos);
    if (!parent.empty() && GetFileAttributesW(parent.c_str()) == INVALID_FILE_ATTRIBUTES) {
        SHCreateDirectoryExW(nullptr, parent.c_str(), nullptr);
    }
}

} // namespace

FetchResult HttpFetch(const std::string& url,
                      const std::map<std::string, std::string>& headers,
                      std::atomic<bool>* cancel,
                      const DataSink& onData,
                      int redirectDepth,
                      std::string* outBody) {
    FetchResult result;
    result.finalUrl = url;
    if (cancel && cancel->load()) {
        result.error = "已取消";
        return result;
    }
    if (redirectDepth > 6) {
        result.error = "重定向次数过多";
        return result;
    }

    const std::wstring wurl = Utf8ToWide(url);
    URL_COMPONENTSW parts;
    ZeroMemory(&parts, sizeof(parts));
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = 1;
    parts.dwHostNameLength = 1;
    parts.dwUrlPathLength = 1;
    parts.dwExtraInfoLength = 1;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &parts)) {
        result.error = "URL 解析失败: " + std::to_string(GetLastError());
        return result;
    }

    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.lpszExtraInfo && parts.dwExtraInfoLength) {
        path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    }

    HandleGuard session(WinHttpOpen(L"Mozilla/5.0",
                                    WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.handle) {
        result.error = "WinHttpOpen 失败: " + std::to_string(GetLastError());
        return result;
    }
    HandleGuard connect(WinHttpConnect(session.handle, host.c_str(), parts.nPort, 0));
    if (!connect.handle) {
        result.error = "WinHttpConnect 失败: " + std::to_string(GetLastError());
        return result;
    }

    const DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    HandleGuard request(WinHttpOpenRequest(connect.handle, L"GET", path.c_str(), nullptr,
                                           WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           flags));
    if (!request.handle) {
        result.error = "WinHttpOpenRequest 失败: " + std::to_string(GetLastError());
        return result;
    }

    WinHttpSetTimeouts(request.handle, 10000, 15000, 30000, 300000);
    for (const auto& pair : headers) {
        const std::wstring line = Utf8ToWide(pair.first + ": " + pair.second);
        WinHttpAddRequestHeaders(request.handle, line.c_str(),
                                 static_cast<DWORD>(line.size()),
                                 WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }

    if (!WinHttpSendRequest(request.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        result.error = "WinHttpSendRequest 失败: " + std::to_string(GetLastError());
        return result;
    }
    if (!WinHttpReceiveResponse(request.handle, nullptr)) {
        result.error = "WinHttpReceiveResponse 失败: " + std::to_string(GetLastError());
        return result;
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                        WINHTTP_NO_HEADER_INDEX);
    result.status = static_cast<int>(status);
    result.contentLength = WideToUtf8(QueryHeader(request.handle, WINHTTP_QUERY_CONTENT_LENGTH));
    result.contentRange = WideToUtf8(QueryHeader(request.handle, WINHTTP_QUERY_CUSTOM, L"Content-Range"));

    // 扫码登录需要从 Set-Cookie 中提取 SESSDATA 等票据；WinHttp 常规查询只能取第一个，
    // 这里解析原始响应头拿到全部 Set-Cookie 行。
    {
        const std::wstring rawHeaders = QueryHeader(request.handle, WINHTTP_QUERY_RAW_HEADERS_CRLF);
        size_t pos = 0;
        while (pos < rawHeaders.size()) {
            const size_t eol = rawHeaders.find(L"\r\n", pos);
            const std::wstring line = rawHeaders.substr(
                pos, eol == std::wstring::npos ? std::wstring::npos : eol - pos);
            pos = (eol == std::wstring::npos) ? rawHeaders.size() : eol + 2;
            if (line.size() > 11) {
                std::wstring name = line.substr(0, 11);
                for (wchar_t& ch : name) ch = towlower(ch);
                if (name == L"set-cookie:") {
                    std::wstring value = line.substr(11);
                    while (!value.empty() && value.front() == L' ') value.erase(value.begin());
                    result.setCookies.push_back(WideToUtf8(value));
                }
            }
        }
    }

    if (status >= 300 && status < 400) {
        const std::string location = WideToUtf8(QueryHeader(request.handle, WINHTTP_QUERY_LOCATION));
        if (!location.empty()) {
            return HttpFetch(AbsoluteUrl(location, parts, url), headers, cancel,
                             onData, redirectDepth + 1, outBody);
        }
    }

    if (status < 200 || status >= 300) {
        result.error = "HTTP " + std::to_string(status);
        return result;
    }

    char buffer[32768];
    for (;;) {
        if (cancel && cancel->load()) {
            result.error = "已取消";
            return result;
        }
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.handle, &available)) {
            result.error = "WinHttpQueryDataAvailable 失败: " + std::to_string(GetLastError());
            return result;
        }
        if (available == 0) {
            break;
        }
        DWORD read = 0;
        if (!WinHttpReadData(request.handle, buffer,
                             std::min<DWORD>(available, static_cast<DWORD>(sizeof(buffer))),
                             &read)) {
            result.error = "WinHttpReadData 失败: " + std::to_string(GetLastError());
            return result;
        }
        if (read == 0) {
            break;
        }
        if (onData) {
            onData(buffer, read);
        }
        if (outBody) {
            outBody->append(buffer, read);
        }
        result.bytes += read;
    }

    result.ok = true;
    return result;
}

FetchResult HttpGet(const std::string& url,
                    const std::map<std::string, std::string>& headers,
                    std::atomic<bool>* cancel) {
    std::string body;
    FetchResult result = HttpFetch(url, headers, cancel, DataSink(), 0, &body);
    result.body = std::move(body);
    return result;
}

std::map<std::string, std::string> CommonHeaders(const std::string& cookie) {
    static const std::string guestBuvid3 = []() {
        GUID guid;
        if (FAILED(CoCreateGuid(&guid))) {
            return std::string("buvid3=00000000-0000-0000-0000-000000000000infoc");
        }
        char buffer[96];
        std::snprintf(buffer, sizeof(buffer),
            "%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02Xinfoc",
            static_cast<unsigned long>(guid.Data1), guid.Data2, guid.Data3,
            guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
            guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
        return std::string("buvid3=") + buffer;
    }();

    std::map<std::string, std::string> headers;
    headers["User-Agent"] = "Mozilla/5.0";
    headers["Referer"] = "https://www.bilibili.com/";
    headers["Accept"] = "*/*";
    std::string finalCookie = cookie;
    if (finalCookie.find("buvid3=") == std::string::npos) {
        finalCookie = finalCookie.empty() ? guestBuvid3 : guestBuvid3 + "; " + finalCookie;
    }
    if (!finalCookie.empty()) {
        headers["Cookie"] = finalCookie;
    }
    return headers;
}

bool DownloadUrlToFile(const std::string& url,
                       const std::wstring& path,
                       const std::map<std::string, std::string>& headers,
                       int threadCount,
                       std::atomic<bool>* cancel,
                       std::function<void(uint64_t, uint64_t)> progress) {
    EnsureParentDirectory(path);

    auto rangeHeaders = headers;
    rangeHeaders["Range"] = "bytes=0-0";
    const FetchResult probe = HttpFetch(url, rangeHeaders, cancel,
                                        [](const char*, size_t) {});
    if (cancel && cancel->load()) {
        return false;
    }

    const uint64_t total = probe.status == 206
                               ? ParseTotalFromRange(probe.contentRange)
                               : strtoull(probe.contentLength.c_str(), nullptr, 10);

    if (probe.status == 206 && total > 0 && threadCount > 1) {
        std::atomic<uint64_t> done(0);
        std::atomic<bool> allOk(true);
        std::vector<std::thread> workers;
        std::vector<std::wstring> partPaths;
        const int count = threadCount < 1 ? 1 : threadCount;
        partPaths.reserve(count);
        for (int i = 0; i < count; ++i) {
            partPaths.push_back(path + L".part" + std::to_wstring(i));
        }

        for (int i = 0; i < count; ++i) {
            const uint64_t begin = total * static_cast<uint64_t>(i) / count;
            const uint64_t end = total * static_cast<uint64_t>(i + 1) / count - 1;
            const std::wstring partPath = partPaths[i];
            workers.emplace_back([&, begin, end, partPath]() {
                FILE* file = nullptr;
                if (_wfopen_s(&file, partPath.c_str(), L"wb") != 0 || !file) {
                    allOk = false;
                    return;
                }
                auto partHeaders = headers;
                partHeaders["Range"] = "bytes=" + std::to_string(begin) + "-" +
                                       std::to_string(end);
                const uint64_t expected = end - begin + 1;
                const FetchResult res = HttpFetch(url, partHeaders, cancel,
                    [&](const char* data, size_t len) {
                        const size_t written = fwrite(data, 1, len, file);
                        done += written;
                        if (progress) {
                            progress(done.load(), total);
                        }
                    });
                fclose(file);
                if (!res.ok || res.bytes != expected) {
                    allOk = false;
                }
            });
        }
        for (auto& worker : workers) {
            worker.join();
        }
        if (!allOk.load() || (cancel && cancel->load())) {
            for (const auto& part : partPaths) {
                DeleteFileW(part.c_str());
            }
            DeleteFileW(path.c_str());
            return false;
        }

        FILE* output = nullptr;
        if (_wfopen_s(&output, path.c_str(), L"wb") != 0 || !output) {
            for (const auto& part : partPaths) {
                DeleteFileW(part.c_str());
            }
            return false;
        }
        std::vector<char> buffer(131072);
        bool merged = true;
        for (const auto& part : partPaths) {
            FILE* input = nullptr;
            if (_wfopen_s(&input, part.c_str(), L"rb") != 0 || !input) {
                merged = false;
                break;
            }
            for (;;) {
                const size_t read = fread(buffer.data(), 1, buffer.size(), input);
                if (read > 0) {
                    fwrite(buffer.data(), 1, read, output);
                }
                if (read < buffer.size()) {
                    break;
                }
            }
            fclose(input);
        }
        fclose(output);
        for (const auto& part : partPaths) {
            DeleteFileW(part.c_str());
        }
        return merged;
    }

    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"wb") != 0 || !file) {
        return false;
    }
    std::atomic<uint64_t> done(0);
    const FetchResult res = HttpFetch(url, headers, cancel,
        [&](const char* data, size_t len) {
            fwrite(data, 1, len, file);
            done += len;
            if (progress) {
                progress(done.load(), total);
            }
        });
    fclose(file);
    if (!res.ok || (cancel && cancel->load())) {
        DeleteFileW(path.c_str());
        return false;
    }
    if (total > 0 && done.load() < total) {
        DeleteFileW(path.c_str());
        return false;
    }
    return true;
}

} // namespace biliwin
