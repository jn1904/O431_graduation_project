/*
 * YOLO 视频检测桥（Drogon -> 独立 Python 检测服务）
 *
 * 数据流：相机帧（Cache 前先判开关）→ HTTP POST 到 detector_service.py →
 * 返回 JSON（归一化检测框）→ 存最近结果并经 /api/vision/live 广播给浏览器。
 *
 * 设计要点：
 *   - 抽帧限速（默认 5 fps），且同一时刻只允许一个在途请求（慢时不排队）；
 *   - 检测服务是独立进程，后端不依赖 torch/ultralytics；
 *   - 结果按 "最近一次" 保存，前端叠加时只会落后一帧左右。
 */
#pragma once

#include <drogon/drogon.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace o431 {

class VisionService : public std::enable_shared_from_this<VisionService> {
  public:
    VisionService(std::string url, bool enabled);

    bool enabled() const
    {
        return enabled_.load();
    }

    void setEnabled(bool on);

    /* 相机帧（JPEG payload），任意线程调用；内部做限速与并发保护 */
    void submitFrame(const char *jpeg, std::size_t len);

    Json::Value statusJson() const;

  private:
    void onResponse(drogon::ReqResult result, const drogon::HttpResponsePtr &resp);

    std::string url_;
    drogon::HttpClientPtr client_;
    std::mutex clientMutex_;
    std::atomic<bool> enabled_{false};
    std::atomic<bool> inFlight_{false};
    std::chrono::steady_clock::time_point lastSubmit_{};
    std::chrono::steady_clock::time_point lastOk_{};

    mutable std::mutex mutex_;
    std::string lastError_;
    std::uint64_t requests_ = 0;
    std::uint64_t errors_ = 0;
    double lastMs_ = 0.0;
    bool lastAlarm_ = false;
    Json::Value lastDetections_{Json::arrayValue};
};

std::shared_ptr<VisionService> &globalVisionService();

}  // namespace o431
