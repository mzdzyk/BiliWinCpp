#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace biliwin {

struct FetchResult {
    bool ok = false;
    int status = 0;
    uint64_t bytes = 0;
    std::string error;
    std::string finalUrl;
    std::string contentLength;
    std::string contentRange;
    std::string body;
    std::vector<std::string> setCookies;  // 原始 Set-Cookie 响应头（扫码登录需要）
};

using DataSink = std::function<void(const char* data, size_t len)>;

FetchResult HttpFetch(const std::string& url,
                      const std::map<std::string, std::string>& headers,
                      std::atomic<bool>* cancel,
                      const DataSink& onData,
                      int redirectDepth = 0,
                      std::string* outBody = nullptr);

FetchResult HttpGet(const std::string& url,
                    const std::map<std::string, std::string>& headers,
                    std::atomic<bool>* cancel);

bool DownloadUrlToFile(const std::string& url,
                       const std::wstring& path,
                       const std::map<std::string, std::string>& headers,
                       int threads,
                       std::atomic<bool>* cancel,
                       std::function<void(uint64_t done, uint64_t total)> progress);

std::map<std::string, std::string> CommonHeaders(const std::string& cookie);

} // namespace biliwin
