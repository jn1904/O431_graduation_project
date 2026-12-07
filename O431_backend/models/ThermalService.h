#pragma once

#include <json/json.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "TelemetryFrame.h"

namespace o431 {

// 热成像 + 环境数据的运行时状态：只保留最新一帧供首次加载与状态查询。
class ThermalService {
  public:
    explicit ThermalService(std::string device = "default")
        : device_(std::move(device))
    {
    }

    const std::string &device() const
    {
        return device_;
    }

    /** 处理一帧热成像（线程安全）。len 必须等于 kThermalBytes 才接受。 */
    void onThermal(const char *data, std::size_t len, uint16_t session, uint32_t tsMs);

    /** 处理一帧环境数据。 */
    void onEnv(std::string_view payload, uint16_t session, uint32_t tsMs);

    /** 最新热成像帧的副本（含 12 字节头，前端可直接用同一套解析器）。 */
    std::optional<std::vector<char>> latest() const;

    /** 状态：在线与否、fps、最新时间戳、环境数据。 */
    Json::Value status() const;

    /** 设备上传会话 ID（用来识别设备重启导致的时间戳归零）。 */
    uint16_t session() const;

  private:
    std::string device_;
    mutable std::mutex mutex_;

    std::vector<char> latest_;
    bool hasThermal_ = false;
    uint16_t session_ = 0;
    uint32_t tsMs_ = 0;
    long long lastWallMs_ = 0;

    std::chrono::steady_clock::time_point fpsStart_{};
    long long fpsFrames_ = 0;
    double fps_ = 0.0;

    bool hasEnv_ = false;
    uint32_t envTsMs_ = 0;
    EnvPayload env_{};
    long long envWallMs_ = 0;
};

/** 全局单例（main.cc 里创建，controller 里使用）。 */
inline std::shared_ptr<ThermalService> &globalThermalService()
{
    static std::shared_ptr<ThermalService> instance;
    return instance;
}

}  // namespace o431
