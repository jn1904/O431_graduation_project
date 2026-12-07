#pragma once

#include <json/json.h>

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "EventRepository.h"
#include "TelemetryFrame.h"

namespace o431 {

// 气体报警事件检测：按环境帧 buzzer 位与预留报警状态区分预警/报警，并保存热成像与相机快照。
class AlarmService {
  public:
    AlarmService(std::shared_ptr<EventRepository> repo,
                 std::filesystem::path eventsDir,
                 int preSec,
                 int postSec);

    // 每收到一帧环境数据调用一次（须在 ThermalService 锁外调用）。
    void onEnv(const EnvPayload &env, long long wallMs, const std::string &device);

    // 查询与 [startMs,endMs] 重叠的报警事件（含前后保护窗口），供录像分段落库判断 pinned。
    std::optional<long long> eventCovering(long long startMs, long long endMs) const;

    // 报警服务运行状态。
    Json::Value status() const;

  private:
    // 开始一个报警事件并落库，同时保存快照。
    void beginEvent(const EnvPayload &env, long long wallMs, const std::string &device,
                    const std::string &level);
    // 结束当前事件并写回结束时间。
    void endEvent(long long endedAtMs);
    // 保存报警瞬间的热成像帧与相机 JPEG。
    void captureSnapshots(long long eventId, const std::string &device);

    std::shared_ptr<EventRepository> repo_;
    std::filesystem::path eventsDir_;
    int preSec_;
    int postSec_;

    mutable std::mutex mutex_;

    bool active_ = false;
    std::string activeDevice_;
    long long eventId_ = 0;
    long long eventStartMs_ = 0;
    long long lastOnMs_ = 0;
    int consecutiveOn_ = 0;
    std::string level_ = "warn";
    EnvPayload eventEnv_{};

    long long lastEventId_ = 0;
    long long lastEndedMs_ = 0;
};

inline std::shared_ptr<AlarmService> &globalAlarmService()
{
    static std::shared_ptr<AlarmService> instance;
    return instance;
}

}  // namespace o431
