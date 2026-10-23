#pragma once

#include <json/json.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "TelemetryFrame.h"

namespace o431 {

/**
 * @brief 热成像 + 环境数据的运行时状态。
 *
 * ESP32 通过 WebSocket 把两类帧传上来：
 *   - 热成像（type=0x02，1536 字节，32x24 int16）
 *   - 环境数据（type=0x03，12 字节：AHT20 温湿度 / MQ5 气体 / 蜂鸣器）
 *
 * 这里只保留"最新一帧"供首次加载（/api/thermal/latest）和状态查询用；
 * 实时流直接由控制器转发给浏览器，不在这里排队（热成像是可丢数据，
 * 积压只会让画面越来越旧）。
 */
class ThermalService {
  public:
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
