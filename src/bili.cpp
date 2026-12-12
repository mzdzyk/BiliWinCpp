#include "bili.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "http.h"
#include "md5.h"
#include "util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <map>
#include <mutex>
#include <regex>
#include <utility>

using json = nlohmann::json;

namespace biliwin {
namespace {

const char* kSearchUrlWbi =
    "https://api.bilibili.com/x/web-interface/wbi/search/type?";
const char* kSearchUrl =
    "https://api.bilibili.com/x/web-interface/search/type?search_type=video&keyword=";
const char* kViewUrl = "https://api.bilibili.com/x/web-interface/view?";
const char* kPlayUrlSigned = "https://api.bilibili.com/x/player/wbi/playurl?";
const char* kPlayUrlPlain = "https://api.bilibili.com/x/player/playurl?";

const int kMixinOrder[64] = {
    46, 47, 18, 2, 53, 8, 23, 32, 15, 50, 10, 31, 58, 3, 45, 35,
    27, 43, 5, 49, 33, 9, 42, 19, 29, 28, 14, 39, 12, 38, 41, 13,
    37, 48, 7, 16, 24, 55, 40, 61, 26, 17, 0, 1, 60, 51, 30, 4,
    22, 25, 54, 21, 56, 59, 6, 63, 57, 62, 11, 36, 20, 34, 44, 52
};

struct WbiCache {
    std::mutex mutex;
    std::string imgKey;
    std::string subKey;
    std::chrono::steady_clock::time_point updated;
};

WbiCache& wbiCache() {
    static WbiCache cache;
    return cache;
}

std::string FileNameFromUrl(const std::string& url) {
    const size_t slash = url.find_last_of('/');
    std::string name = slash == std::string::npos ? url : url.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    return dot == std::string::npos ? name : name.substr(0, dot);
}

bool RefreshWbiKeys(const std::string& cookie, std::atomic<bool>* cancel,
                    std::string& imgKey, std::string& subKey, std::string& error) {
    const FetchResult res = HttpGet("https://api.bilibili.com/x/web-interface/nav",
                                    CommonHeaders(cookie), cancel);
    if (!res.ok || res.body.empty()) {
        error = "获取 WBI 密钥失败: " + (res.error.empty() ? "空响应" : res.error);
        return false;
    }
    const auto j = json::parse(res.body, nullptr, false);
    if (j.is_discarded() || !j.contains("data") ||
        !j["data"].contains("wbi_img")) {
        error = "WBI 密钥响应格式异常";
        return false;
    }
    const auto wbi = j["data"]["wbi_img"];
    imgKey = FileNameFromUrl(wbi.value("img_url", std::string()));
    subKey = FileNameFromUrl(wbi.value("sub_url", std::string()));
    if (imgKey.empty() || subKey.empty()) {
        error = "WBI 密钥为空";
        return false;
    }
    return true;
}

bool GetWbiKeys(const std::string& cookie, std::atomic<bool>* cancel,
                std::string& imgKey, std::string& subKey, std::string& error) {
    WbiCache& cache = wbiCache();
    std::lock_guard<std::mutex> guard(cache.mutex);
    const auto now = std::chrono::steady_clock::now();
    if (!cache.imgKey.empty() && !cache.subKey.empty() &&
        std::chrono::duration_cast<std::chrono::minutes>(now - cache.updated).count() < 30) {
        imgKey = cache.imgKey;
        subKey = cache.subKey;
        return true;
    }
    if (!RefreshWbiKeys(cookie, cancel, imgKey, subKey, error)) {
        return false;
    }
    cache.imgKey = imgKey;
    cache.subKey = subKey;
    cache.updated = now;
    return true;
}

std::string BuildWbiQuery(std::map<std::string, std::string> params,
                          const std::string& imgKey, const std::string& subKey) {
    const std::string raw = imgKey + subKey;
    std::string mixin;
    mixin.reserve(32);
    for (int i = 0; i < 32; ++i) {
        const size_t index = static_cast<size_t>(kMixinOrder[i]);
        if (index < raw.size()) {
            mixin.push_back(raw[index]);
        }
    }

    params["wts"] = std::to_string(static_cast<long long>(std::time(nullptr)));
    for (auto& pair : params) {
        pair.second.erase(std::remove_if(pair.second.begin(), pair.second.end(),
            [](char c) {
                return c == '!' || c == '\'' || c == '(' || c == ')' || c == '*';
            }), pair.second.end());
    }

    std::string query;
    for (const auto& pair : params) {
        if (!query.empty()) {
            query.push_back('&');
        }
        query += pair.first + "=" + UrlEncode(pair.second);
    }
    const std::string signature = md5(query + mixin);
    return query + "&w_rid=" + signature;
}

// B 站搜索结果里的 duration 是字符串，格式随长度变化：
//   不足 1 小时 -> "mm:ss"（例 "04:12"）
//   1 小时以上 -> "h:mm:ss"（例 "1:02:33"）
// 旧实现直接 sscanf("%d:%d:%d")，对 "04:12" 只匹配到两段，被当成 4 小时 12 分，
// 于是 4 分钟的视频在列表里显示成 4:12:00。这里改成按冒号分段再逐段进位。
int ParseDuration(const std::string& value) {
    int parts[4] = {0, 0, 0, 0};
    int count = 0;
    long long acc = 0;
    bool hasDigit = false;
    for (size_t i = 0; i < value.size(); ++i) {
        const char c = value[i];
        if (c >= '0' && c <= '9') {
            acc = acc * 10 + (c - '0');
            if (acc > 35999999) {
                return 0;  // 数字离谱到不像时长，直接放弃
            }
            hasDigit = true;
        } else if (c == ':') {
            if (!hasDigit) {
                return 0;
            }
            if (count < 4) parts[count] = static_cast<int>(acc);
            ++count;
            acc = 0;
            hasDigit = false;
        } else if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            continue;  // 容忍前后/中间的空白
        } else {
            return 0;  // 出现 "04:12 / 弹幕" 之类的杂字符就不再猜
        }
    }
    if (!hasDigit) {
        return 0;
    }
    if (count < 4) parts[count] = static_cast<int>(acc);
    ++count;
    if (count > 3) {
        return 0;
    }
    // 从左到右逐段乘 60：h:mm:ss -> h*3600+m*60+s，mm:ss -> m*60+s，纯数字 -> 秒
    long long seconds = 0;
    for (int i = 0; i < count; ++i) {
        seconds = seconds * 60 + parts[i];
    }
    return static_cast<int>(seconds);
}

// 个别接口会把 duration 直接给成整数秒。统一走这里，避免类型不匹配抛异常。
int DurationFromJson(const json& item) {
    if (!item.contains("duration")) {
        return 0;
    }
    const auto& value = item["duration"];
    if (value.is_string()) {
        return ParseDuration(value.get<std::string>());
    }
    if (value.is_number_integer()) {
        return value.get<int>();
    }
    if (value.is_number()) {
        return static_cast<int>(value.get<double>());
    }
    return 0;
}

std::string JsonText(const json& object, const char* key) {
    if (!object.contains(key)) {
        return "";
    }
    const auto& value = object[key];
    if (value.is_string()) {
        return value.get<std::string>();
    }
    if (value.is_number()) {
        return value.dump();
    }
    return "";
}

std::string JsonString(const json& object, const char* a, const char* b = nullptr) {
    if (object.contains(a)) {
        return object.value(a, std::string());
    }
    if (b && object.contains(b)) {
        return object.value(b, std::string());
    }
    return "";
}

std::string ApiError(const json& j, const std::string& fallback) {
    if (!j.is_discarded() && j.contains("message")) {
        return j.value("message", fallback);
    }
    return fallback;
}

// B 站接口里的封面地址常见 "//i0.hdslb.com/..." 形式，补全协议后才能被 WebView2 加载。
std::string NormalizeUrl(std::string url) {
    if (url.empty()) return url;
    if (url.rfind("//", 0) == 0) return "https:" + url;
    if (url.rfind("http://", 0) == 0) return "https://" + url.substr(7);
    return url;
}

const Stream* SelectVideoStream(const PlayInfo& info, int qn) {
    const Stream* withinLimit = nullptr;
    const Stream* highest = nullptr;
    for (const auto& stream : info.videos) {
        if (!highest || stream.id > highest->id) {
            highest = &stream;
        }
        if (stream.id > qn) {
            continue;
        }
        const bool isH264 = stream.codecs.rfind("avc", 0) == 0;
        if (!withinLimit) {
            withinLimit = &stream;
            continue;
        }
        const bool currentH264 = withinLimit->codecs.rfind("avc", 0) == 0;
        if ((isH264 && !currentH264) ||
            (isH264 == currentH264 && stream.id > withinLimit->id)) {
            withinLimit = &stream;
        }
    }
    return withinLimit ? withinLimit : highest;
}

const Stream* SelectAudioStream(const PlayInfo& info) {
    const Stream* best = nullptr;
    for (const auto& stream : info.audios) {
        if (!best || stream.id > best->id ||
            (stream.id == best->id && stream.bandwidth > best->bandwidth)) {
            best = &stream;
        }
    }
    return best;
}

bool DownloadStream(const Stream& stream, const std::wstring& path,
                    const std::string& cookie, int threads,
                    std::atomic<bool>* cancel,
                    std::function<void(uint64_t, uint64_t)> progress,
                    std::function<void(const std::wstring&)> log) {
    const auto headers = CommonHeaders(cookie);
    std::vector<std::string> candidates;
    candidates.push_back(stream.baseUrl);
    for (const auto& url : stream.backupUrls) {
        candidates.push_back(url);
    }
    for (size_t i = 0; i < candidates.size(); ++i) {
        if (candidates[i].empty() || (cancel && cancel->load())) {
            continue;
        }
        log(L"下载流 " + std::to_wstring(i + 1) + L"/" +
            std::to_wstring(candidates.size()) + L" ...");
        if (DownloadUrlToFile(candidates[i], path, headers, threads, cancel, progress)) {
            return true;
        }
        log(L"该线路失败，尝试备用线路");
    }
    return false;
}

bool MuxToMp4(const std::wstring& video, const std::wstring& audio,
              const std::wstring& output, std::wstring& error) {
    std::wstring ffmpeg;
    if (!FindFfmpeg(ffmpeg)) {
        error = L"未找到 ffmpeg.exe：已保留分离的音视频文件";
        return false;
    }

    std::wstring command = L"\"" + ffmpeg + L"\" -y -loglevel error -i \"" + video + L"\"";
    if (!audio.empty()) {
        command += L" -i \"" + audio + L"\" -map 0:v:0 -map 1:a:0";
    }
    command += L" -c copy -movflags +faststart \"" + output + L"\"";

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');
    if (!CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        error = L"启动 ffmpeg 失败: " + std::to_wstring(GetLastError());
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (code != 0) {
        error = L"ffmpeg 合流失败，退出码 " + std::to_wstring(code);
        return false;
    }
    if (!video.empty() && !audio.empty() && GetFileAttributesW(video.c_str()) != INVALID_FILE_ATTRIBUTES) {
        DeleteFileW(video.c_str());
    }
    if (!audio.empty() && GetFileAttributesW(audio.c_str()) != INVALID_FILE_ATTRIBUTES) {
        DeleteFileW(audio.c_str());
    }
    return true;
}

} // namespace

bool BiliClient::parseVideoRef(const std::string& input, VideoRef& out,
                               std::atomic<bool>* cancel) {
    const std::string text = Trim(input);
    std::smatch match;
    if (std::regex_search(text, match, std::regex("(BV[0-9A-Za-z]{10})"))) {
        out.isAv = false;
        out.id = match[1].str();
        return true;
    }
    if (std::regex_search(text, match, std::regex("(av[0-9]+)", std::regex::icase))) {
        out.isAv = true;
        out.id = match[1].str();
        return true;
    }
    if (text.find("b23.tv") != std::string::npos ||
        text.rfind("http://", 0) == 0 || text.rfind("https://", 0) == 0) {
        const auto headers = CommonHeaders("");
        const FetchResult res = HttpGet(text, headers, cancel);
        const std::string finalText = res.finalUrl.empty() ? text : res.finalUrl;
        if (std::regex_search(finalText, match, std::regex("(BV[0-9A-Za-z]{10})"))) {
            out.isAv = false;
            out.id = match[1].str();
            return true;
        }
        if (std::regex_search(finalText, match, std::regex("(av[0-9]+)", std::regex::icase))) {
            out.isAv = true;
            out.id = match[1].str();
            return true;
        }
    }
    return false;
}

bool BiliClient::search(const std::string& keyword, std::vector<SearchItem>& out,
                        std::atomic<bool>* cancel, int page, int* totalPages) {
    out.clear();
    if (totalPages) *totalPages = 0;
    if (keyword.empty()) {
        lastError = "请输入搜索关键词";
        return false;
    }
    if (page < 1) page = 1;
    const std::string pageStr = std::to_string(page);
    const std::string query = "search_type=video&keyword=" + UrlEncode(keyword) +
                              "&page=" + pageStr;
    std::vector<std::string> urls;
    urls.push_back(std::string(kSearchUrlWbi) + query);
    urls.push_back(std::string(kSearchUrl) + UrlEncode(keyword) + "&page=" + pageStr);

    for (const auto& url : urls) {
        const FetchResult res = HttpGet(url, CommonHeaders(cookie), cancel);
        if (!res.ok || res.body.empty()) {
            lastError = "搜索请求失败: " + (res.error.empty() ? "空响应" : res.error);
            continue;
        }
        const auto j = json::parse(res.body, nullptr, false);
        if (j.is_discarded()) {
            lastError = "搜索响应解析失败";
            continue;
        }
        if (j.value("code", -1) != 0) {
            lastError = ApiError(j, "搜索接口返回错误");
            continue;
        }
        if (totalPages) {
            // data.page 是当前页码（数字）；总页数在 data.numPages，
            // 每页条数在 data.pagesize，结果总数在 data.numResults。
            int pages = j["data"].value("numPages", 0);
            if (pages <= 0) {
                const int total = j["data"].value("numResults", 0);
                const int pageSize = j["data"].value("pagesize", 20);
                if (total > 0 && pageSize > 0) pages = (total + pageSize - 1) / pageSize;
            }
            *totalPages = pages;
        }
        if (!j["data"].contains("result")) {
            lastError = "搜索没有返回结果";
            continue;
        }
        for (const auto& item : j["data"]["result"]) {
            SearchItem row;
            row.bvid = item.value("bvid", std::string());
            row.title = StripHtmlTags(item.value("title", std::string()));
            row.author = item.value("author", std::string());
            row.cover = NormalizeUrl(JsonString(item, "pic", "cover"));
            row.duration = DurationFromJson(item);
            row.play = JsonText(item, "play");
            row.danmaku = JsonText(item, "danmaku");
            row.pubdate = item.value("pubdate", 0);
            if (!row.bvid.empty()) {
                out.push_back(row);
            }
        }
        return true;
    }
    return false;
}

bool BiliClient::qrGenerate(std::string& outUrl, std::string& outKey,
                            std::atomic<bool>* cancel) {
    const std::string url =
        "https://passport.bilibili.com/x/passport-login/web/qrcode/generate";
    auto headers = CommonHeaders(cookie);
    headers["Referer"] = "https://www.bilibili.com/";
    const FetchResult res = HttpGet(url, headers, cancel);
    if (!res.ok || res.body.empty()) {
        lastError = "获取二维码失败: " + (res.error.empty() ? "空响应" : res.error);
        return false;
    }
    const auto j = json::parse(res.body, nullptr, false);
    if (j.is_discarded() || j.value("code", -1) != 0 || !j.contains("data")) {
        lastError = "二维码接口返回错误: " + ApiError(j, "未知错误");
        return false;
    }
    outUrl = j["data"].value("url", std::string());
    outKey = j["data"].value("qrcode_key", std::string());
    if (outUrl.empty() || outKey.empty()) {
        lastError = "二维码响应缺少 url 或 qrcode_key";
        return false;
    }
    return true;
}

std::string BiliClient::qrPoll(const std::string& key, std::string& cookies,
                               std::atomic<bool>* cancel) {
    const std::string url =
        "https://passport.bilibili.com/x/passport-login/web/qrcode/poll?qrcode_key=" +
        UrlEncode(key) + "&source=main-fe-header";
    auto headers = CommonHeaders(cookie);
    headers["Referer"] = "https://www.bilibili.com/";
    const FetchResult res = HttpGet(url, headers, cancel);
    if (!res.ok || res.body.empty()) {
        lastError = "轮询失败: " + (res.error.empty() ? "空响应" : res.error);
        return "waiting";
    }
    const auto j = json::parse(res.body, nullptr, false);
    if (j.is_discarded() || !j.contains("data")) {
        lastError = "轮询响应解析失败";
        return "waiting";
    }
    const int code = j["data"].value("code", -1);
    if (code == 0) {
        // 从 Set-Cookie 头合并出完整 Cookie（含 SESSDATA / bili_jct 等）
        std::map<std::string, std::string> kv;
        auto splitInto = [&](const std::string& ck) {
            size_t pos = 0;
            while (pos < ck.size()) {
                size_t semi = ck.find(';', pos);
                std::string item = ck.substr(
                    pos, semi == std::string::npos ? std::string::npos : semi - pos);
                pos = (semi == std::string::npos) ? ck.size() : semi + 1;
                size_t eq = item.find('=');
                if (eq == std::string::npos) continue;
                std::string k = item.substr(0, eq);
                std::string v = item.substr(eq + 1);
                while (!k.empty() && (k.front() == ' ')) k.erase(k.begin());
                while (!k.empty() && (k.back() == ' ')) k.pop_back();
                if (!k.empty() && !v.empty()) kv[k] = v;
            }
        };
        splitInto(cookie);
        for (const auto& line : res.setCookies) splitInto(line);

        cookies.clear();
        for (const auto& pair : kv) {
            if (pair.second.empty() || pair.second == "deleted") continue;
            if (!cookies.empty()) cookies += "; ";
            cookies += pair.first + "=" + pair.second;
        }
        // 轮询响应体里也可能带 cookie 字符串（部分接口版本）
        if (cookies.find("SESSDATA=") == std::string::npos) {
            const std::string bodyCookie = j["data"].value("cookie", std::string());
            if (!bodyCookie.empty()) cookies = cookies.empty() ? bodyCookie : cookies + "; " + bodyCookie;
        }
        return "ok";
    }
    if (code == 86090) return "scanned";
    if (code == 86038) return "expired";
    return "waiting";
}

bool BiliClient::getVideoInfo(const std::string& input, VideoInfo& out,
                              std::atomic<bool>* cancel) {
    VideoRef ref;
    if (!parseVideoRef(input, ref, cancel)) {
        lastError = "无法从输入中识别 BV 号 / av 号";
        return false;
    }
    const std::string query = ref.isAv ? ("aid=" + ref.id.substr(2))
                                       : ("bvid=" + ref.id);
    const FetchResult res = HttpGet(std::string(kViewUrl) + query,
                                    CommonHeaders(cookie), cancel);
    if (!res.ok || res.body.empty()) {
        lastError = "获取视频信息失败: " + (res.error.empty() ? "空响应" : res.error);
        return false;
    }
    const auto j = json::parse(res.body, nullptr, false);
    if (j.is_discarded()) {
        lastError = "视频信息解析失败";
        return false;
    }
    if (j.value("code", -1) != 0) {
        lastError = ApiError(j, "视频信息接口返回错误");
        return false;
    }
    const auto& data = j["data"];
    out.bvid = data.value("bvid", std::string());
    out.aid = std::to_string(data.value("aid", static_cast<long long>(0)));
    out.title = data.value("title", std::string());
    out.cover = NormalizeUrl(JsonString(data, "pic", "cover"));
    out.desc = data.value("desc", std::string());
    out.duration = data.value("duration", 0);
    out.pubdate = data.value("pubdate", static_cast<long long>(0));
    if (data.contains("owner")) {
        out.owner = data["owner"].value("name", std::string());
        out.ownerFace = NormalizeUrl(data["owner"].value("face", std::string()));
    }
    if (data.contains("stat")) {
        const auto& stat = data["stat"];
        out.view = stat.value("view", static_cast<long long>(0));
        out.danmaku = stat.value("danmaku", static_cast<long long>(0));
        out.reply = stat.value("reply", static_cast<long long>(0));
        out.like = stat.value("like", static_cast<long long>(0));
        out.coin = stat.value("coin", static_cast<long long>(0));
        out.favorite = stat.value("favorite", static_cast<long long>(0));
        out.share = stat.value("share", static_cast<long long>(0));
    }
    out.pages.clear();
    if (data.contains("pages")) {
        for (const auto& page : data["pages"]) {
            VideoPage p;
            p.page = page.value("page", 1);
            p.cid = std::to_string(page.value("cid", static_cast<long long>(0)));
            p.part = page.value("part", std::string());
            p.duration = page.value("duration", 0);
            out.pages.push_back(p);
        }
    }
    if (out.pages.empty() || out.bvid.empty()) {
        lastError = "视频没有可用的分 P 信息";
        return false;
    }
    return true;
}

bool BiliClient::getPlayInfo(const std::string& bvid, const std::string& aid,
                             const std::string& cid, int qn, PlayInfo& out,
                             std::atomic<bool>* cancel) {
    if (cid.empty()) {
        lastError = "缺少 CID，请先解析视频";
        return false;
    }

    std::map<std::string, std::string> params;
    if (!bvid.empty()) {
        params["bvid"] = bvid;
    } else if (!aid.empty() && aid != "0") {
        params["aid"] = aid;
    }
    params["cid"] = cid;
    params["qn"] = std::to_string(qn);
    params["fnval"] = "16";
    params["fnver"] = "0";
    params["fourk"] = "1";

    std::string url;
    std::string imgKey, subKey, error;
    if (GetWbiKeys(cookie, cancel, imgKey, subKey, error)) {
        url = std::string(kPlayUrlSigned) + BuildWbiQuery(params, imgKey, subKey);
    } else {
        std::string plain;
        for (const auto& pair : params) {
            if (!plain.empty()) {
                plain += "&";
            }
            plain += pair.first + "=" + UrlEncode(pair.second);
        }
        url = std::string(kPlayUrlPlain) + plain;
    }

    FetchResult res = HttpGet(url, CommonHeaders(cookie), cancel);
    if (!res.ok || res.body.empty()) {
        lastError = "获取播放地址失败: " + (res.error.empty() ? "空响应" : res.error);
        return false;
    }

    auto j = json::parse(res.body, nullptr, false);
    if (j.is_discarded()) {
        lastError = "播放地址解析失败";
        return false;
    }
    if (j.value("code", -1) != 0) {
        // WBI 签名失效时退回无签名接口再试一次。
        std::string plain;
        for (const auto& pair : params) {
            if (!plain.empty()) {
                plain += "&";
            }
            plain += pair.first + "=" + UrlEncode(pair.second);
        }
        res = HttpGet(std::string(kPlayUrlPlain) + plain, CommonHeaders(cookie), cancel);
        j = json::parse(res.body, nullptr, false);
        if (!res.ok || j.is_discarded() || j.value("code", -1) != 0) {
            lastError = ApiError(j, "播放地址接口返回错误");
            return false;
        }
    }

    const auto& data = j["data"];
    out.videos.clear();
    out.audios.clear();
    out.acceptQualities.clear();
    out.acceptDescriptions.clear();

    if (data.contains("accept_quality")) {
        for (const auto& q : data["accept_quality"]) {
            out.acceptQualities.push_back(q.get<int>());
        }
    }
    if (data.contains("accept_description")) {
        for (const auto& d : data["accept_description"]) {
            out.acceptDescriptions.push_back(d.get<std::string>());
        }
    }
    if (!data.contains("dash")) {
        lastError = "接口未返回 DASH 流（可能是互动视频或需要登录）";
        return false;
    }
    const auto& dash = data["dash"];
    auto readStreams = [](const json& array) {
        std::vector<Stream> result;
        for (const auto& item : array) {
            Stream s;
            s.id = item.value("id", 0);
            s.width = item.value("width", 0);
            s.height = item.value("height", 0);
            s.codecs = item.value("codecs", std::string());
            s.bandwidth = item.value("bandwidth", static_cast<uint64_t>(0));
            s.baseUrl = JsonString(item, "baseUrl", "base_url");
            for (const char* key : {"backupUrl", "backup_url"}) {
                if (item.contains(key)) {
                    for (const auto& url : item[key]) {
                        s.backupUrls.push_back(url.get<std::string>());
                    }
                }
            }
            result.push_back(s);
        }
        return result;
    };
    if (dash.contains("video")) {
        out.videos = readStreams(dash["video"]);
    }
    if (dash.contains("audio")) {
        out.audios = readStreams(dash["audio"]);
    }
    if (out.videos.empty() && out.audios.empty()) {
        lastError = "没有可用的音视频流";
        return false;
    }
    return true;
}

bool RunDownload(const DownloadOptions& options,
                 std::atomic<bool>* cancel,
                 std::function<void(int, uint64_t, uint64_t)> progress,
                 std::function<void(const std::wstring&)> log,
                 std::wstring* outFile) {
    if (options.directory.empty()) {
        log(L"错误：未设置下载目录");
        return false;
    }

    BiliClient client;
    client.cookie = options.cookie;
    PlayInfo info;
    if (!client.getPlayInfo(options.bvid, options.aid, options.cid, options.qn,
                            info, cancel)) {
        log(L"错误：获取播放地址失败 - " + Utf8ToWide(client.lastError));
        return false;
    }

    const Stream* video = nullptr;
    const Stream* audio = nullptr;
    if (options.mode != DownloadMode::AudioOnly) {
        video = SelectVideoStream(info, options.qn);
        if (!video) {
            log(L"错误：没有可用的视频流");
            return false;
        }
        log(L"视频流: " + Utf8ToWide(video->codecs) + L" " +
            std::to_wstring(video->width) + L"x" + std::to_wstring(video->height));
    }
    if (options.mode != DownloadMode::VideoOnly) {
        audio = SelectAudioStream(info);
        if (!audio) {
            log(L"错误：没有可用的音频流");
            return false;
        }
        log(L"音频流: " + std::to_wstring(audio->id) + L" / " +
            FormatBytes(audio->bandwidth / 8) + L"/s");
    }

    const std::wstring base = options.directory + L"\\" +
                              SanitizeFileName(Utf8ToWide(options.title));
    auto stageProgress = [&](int from, int to) {
        return [from, to, progress](uint64_t done, uint64_t total) {
            if (!progress) {
                return;
            }
            if (total == 0) {
                // 服务端没给总长度时也要把已下载字节推给界面，避免进度条一直停在 0%
                progress(from, done, 0);
                return;
            }
            const int percent = static_cast<int>(done * 100 / total);
            progress(from + static_cast<int>((to - from) * percent / 100), done, total);
        };
    };

    if (options.mode == DownloadMode::AudioOnly) {
        const std::wstring output = base + L".m4a";
        log(L"开始下载音频 -> " + output);
        if (!DownloadStream(*audio, output, options.cookie, options.threads,
                            cancel, stageProgress(0, 100), log)) {
            log(L"错误：音频下载失败");
            return false;
        }
        log(L"完成: " + output);
        if (outFile) *outFile = output;
        return true;
    }

    const std::wstring videoTemp = base + L".video.m4s";
    const std::wstring audioTemp = base + L".audio.m4s";

    if (!DownloadStream(*video, videoTemp, options.cookie, options.threads,
                        cancel, stageProgress(0, audio ? 70 : 100), log)) {
        log(L"错误：视频流下载失败");
        return false;
    }
    if (cancel && cancel->load()) {
        return false;
    }

    if (audio) {
        if (!DownloadStream(*audio, audioTemp, options.cookie, options.threads,
                            cancel, stageProgress(70, 100), log)) {
            log(L"错误：音频流下载失败");
            return false;
        }
    }

    const std::wstring output = base + L".mp4";
    log(L"正在合流 -> " + output);
    std::wstring muxError;
    if (MuxToMp4(videoTemp, audio ? audioTemp : L"", output, muxError)) {
        log(L"完成: " + output);
        if (outFile) *outFile = output;
        return true;
    }

    log(L"警告: " + muxError);
    if (!audio) {
        log(L"视频已保存为: " + videoTemp);
        if (outFile) *outFile = videoTemp;
        return true;
    }
    log(L"分离流已保留: " + videoTemp + L" / " + audioTemp);
    if (outFile) *outFile = videoTemp;
    return true;
}

} // namespace biliwin
