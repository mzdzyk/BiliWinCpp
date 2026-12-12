#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace biliwin {

struct SearchItem {
    std::string bvid;
    std::string title;
    std::string author;
    std::string cover;    // 封面（已补全 https: 协议）
    std::string play;
    std::string danmaku;
    int duration = 0;
    int pubdate = 0;
};

struct VideoPage {
    int page = 1;
    std::string cid;
    std::string part;
    int duration = 0;
};

struct VideoInfo {
    std::string bvid;
    std::string aid;
    std::string title;
    std::string cover;      // 封面
    std::string desc;       // 简介
    std::string owner;      // UP 主昵称
    std::string ownerFace;  // UP 主头像
    long long view = 0;
    long long danmaku = 0;
    long long reply = 0;
    long long like = 0;
    long long coin = 0;
    long long favorite = 0;
    long long share = 0;
    long long pubdate = 0;
    int duration = 0;
    std::vector<VideoPage> pages;
};

struct Stream {
    int id = 0;
    int width = 0;
    int height = 0;
    std::string codecs;
    uint64_t bandwidth = 0;
    std::string baseUrl;
    std::vector<std::string> backupUrls;
};

struct PlayInfo {
    std::vector<Stream> videos;
    std::vector<Stream> audios;
    std::vector<int> acceptQualities;
    std::vector<std::string> acceptDescriptions;
};

struct VideoRef {
    bool isAv = false;
    std::string id;
};

enum class DownloadMode {
    Muxed = 0,    // 视频 + 音频 -> MP4
    AudioOnly = 1, // 仅音频 -> M4A
    VideoOnly = 2  // 仅视频 -> M4S / MP4
};

struct DownloadOptions {
    std::string bvid;
    std::string aid;
    std::string cid;
    std::string title;
    int qn = 64;
    DownloadMode mode = DownloadMode::Muxed;
    int threads = 4;
    std::wstring directory;
    std::string cookie;
};

class BiliClient {
public:
    std::string cookie;
    std::string lastError;

    // 搜索，page 从 1 开始；totalPages 输出总页数（可用时）
    bool search(const std::string& keyword, std::vector<SearchItem>& out,
                std::atomic<bool>* cancel, int page = 1, int* totalPages = nullptr);

    // ---------- 扫码登录 ----------
    // 获取二维码：成功时 outUrl 为二维码内容，outKey 为轮询 key
    bool qrGenerate(std::string& outUrl, std::string& outKey, std::atomic<bool>* cancel);
    // 轮询扫码状态：返回 waiting / scanned / expired / ok
    // ok 时 cookies 为从响应头合并出的完整 Cookie（含 SESSDATA）
    std::string qrPoll(const std::string& key, std::string& cookies,
                       std::atomic<bool>* cancel);

    bool getVideoInfo(const std::string& input, VideoInfo& out,
                      std::atomic<bool>* cancel);

    bool getPlayInfo(const std::string& bvid, const std::string& aid,
                     const std::string& cid, int qn, PlayInfo& out,
                     std::atomic<bool>* cancel);

    static bool parseVideoRef(const std::string& input, VideoRef& out,
                              std::atomic<bool>* cancel);
};

bool RunDownload(const DownloadOptions& options,
                 std::atomic<bool>* cancel,
                 std::function<void(int, uint64_t, uint64_t)> progress,
                 std::function<void(const std::wstring&)> log,
                 std::wstring* outFile = nullptr);

} // namespace biliwin
