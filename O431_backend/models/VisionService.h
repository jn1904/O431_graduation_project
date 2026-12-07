// YOLO 检测桥：相机帧 HTTP POST 到独立 Python 检测服务，结果存最近一次并经 /api/vision/live 广播。
#pragma once

#include <drogon/drogon.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace o431 {

class EventRepository;

class VisionService : public std::enable_shared_from_this<VisionService> {
  public:
    VisionService(std::string url,
                  bool enabled,
                  std::filesystem::path eventsDir,
                  std::shared_ptr<EventRepository> events,
                  std::string device = "default");
    ~VisionService();

    VisionService(const VisionService &) = delete;
    VisionService &operator=(const VisionService &) = delete;

    bool enabled() const
    {
        return enabled_.load();
    }

    void setEnabled(bool on);

    /* 相机帧（JPEG payload），任意线程调用；内部做限速与并发保护 */
    void submitFrame(const char *jpeg, std::size_t len);

    // 检测服务运行状态。
    Json::Value statusJson() const;

  private:
    // 处理检测服务的 HTTP 响应并更新最近结果。
    void onResponse(drogon::ReqResult result, const drogon::HttpResponsePtr &resp,
                    const std::string &frame);

    // 跌倒事件状态机（连续帧确认 + 保持时间）。
    void updateFallTracking(bool fallPresent, const Json::Value &detections,
                            double maxConf, const std::string &frame);
    // 开始一个跌倒事件并落库、保存快照。
    void startFallEvent(long long startedAtMs, const std::string &frame);
    // 结束当前跌倒事件。
    void endFallEvent(long long endedAtMs);
    // 定时检查并结束超时未更新的跌倒事件。
    void watchdogLoop();

    std::string url_;
    std::string device_;
    drogon::HttpClientPtr client_;
    std::mutex clientMutex_;
    std::atomic<bool> enabled_{false};
    std::atomic<bool> inFlight_{false};
    std::chrono::steady_clock::time_point lastSubmit_{};
    std::chrono::steady_clock::time_point lastOk_{};

    std::filesystem::path eventsDir_;
    std::shared_ptr<EventRepository> events_;

    mutable std::mutex mutex_;
    std::string lastError_;
    std::uint64_t requests_ = 0;
    std::uint64_t errors_ = 0;
    double lastMs_ = 0.0;
    bool lastAlarm_ = false;
    Json::Value lastDetections_{Json::arrayValue};

    /* 跌倒事件状态（onResponse 与 watchdog 线程共享） */
    mutable std::mutex fallMutex_;
    bool fallActive_ = false;
    int fallStreak_ = 0;
    int fallFrames_ = 0;
    long long fallEventId_ = 0;
    long long firstFallAtMs_ = 0;
    long long lastFallAtMs_ = 0;
    long long fallStartedAtMs_ = 0;
    double fallMaxConf_ = 0.0;
    Json::Value fallFirstDetections_{Json::arrayValue};

    std::atomic<bool> stop_{false};
    std::thread watchdog_;
};

std::shared_ptr<VisionService> &globalVisionService();

}  // namespace o431
