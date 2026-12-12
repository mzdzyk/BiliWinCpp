// controller.h - 业务控制器：接收前端命令，调度下载内核，回推事件
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../bili.h"

namespace app {

class Controller {
public:
    Controller();
    ~Controller();

    // JS 侧通过 window.chrome.webview.postMessage 发来的 JSON 命令
    void HandleMessage(const std::string& json);
    void Shutdown();

private:
    void Bootstrap();

    void OnSearch(const std::string& keyword, int page);
    void OnParse(const std::string& input, bool autostart);
    void OnQualities(const std::string& cid);
    void OnDownload(int pageIndex, int qn, const std::string& mode, const std::string& dir);
    void OnStop();
    void OnLoginStart();
    void OnLoginCancel();
    void OnSaveSettings(const std::string& cookie, const std::string& dir);
    void OnBrowseFolder();
    void OnOpenFolder(const std::string& path);
    void OnOpenUrl(const std::string& url);
    void OnClearCookie();

    void LoadConfig();
    void SaveConfig() const;
    std::wstring ConfigPath() const;
    std::string CurrentCookie() const;
    void StartWorker(std::function<void()> fn);

    mutable std::mutex mutex_;
    std::string cookie_;
    std::wstring directory_;
    biliwin::VideoInfo video_;
    std::string videoInput_;
    bool downloading_ = false;

    std::atomic<bool> cancel_{false};
    std::atomic<bool> loginCancel_{false};
    std::vector<std::thread> workers_;
    bool shuttingDown_ = false;
};

} // namespace app
