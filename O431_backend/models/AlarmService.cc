#include "AlarmService.h"

#include <drogon/drogon.h>

#include <cstdio>
#include <fstream>
#include <system_error>

#include "CameraService.h"
#include "DeviceRegistry.h"
#include "ThermalService.h"

namespace o431 {

namespace {

constexpr int kAlarmConsecutiveSamples = 3;  /* 约 1.5 s 连续响 -> alarm */

bool writeFile(const std::filesystem::path &path, const char *data, std::size_t len)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }
    out.write(data, static_cast<std::streamsize>(len));
    out.flush();
    return out.good();
}

}  // namespace

AlarmService::AlarmService(std::shared_ptr<EventRepository> repo,
                           std::filesystem::path eventsDir,
                           int preSec,
                           int postSec)
    : repo_(std::move(repo)),
      eventsDir_(std::move(eventsDir)),
      preSec_(preSec),
      postSec_(postSec)
{
    std::error_code ec;
    std::filesystem::create_directories(eventsDir_, ec);
}

void AlarmService::onEnv(const EnvPayload &env, long long wallMs,
                         const std::string &device)
{
    std::lock_guard<std::mutex> lock(mutex_);

    // reserved[0] 是 STM32 报警逻辑状态（0 正常/1 预警/2 报警），不受静音影响；旧固件回退 buzzer 位。
    const uint8_t logical = env.reserved[0];
    const bool on = logical != 0 || env.buzzer != 0;

    if (!active_) {
        if (on) {
            beginEvent(env, wallMs, device, logical == 2 ? "alarm" : "warn");
        }
        return;
    }

    if (on) {
        lastOnMs_ = wallMs;

        if (logical == 2) {
            if (level_ != "alarm") {
                level_ = "alarm";
                if (eventId_ != 0) {
                    try {
                        repo_->updateLevel(eventId_, level_);
                    } catch (const std::exception &e) {
                        LOG_WARN << "alarm: 升级事件等级失败: " << e.what();
                    }
                }
            }
            consecutiveOn_ = kAlarmConsecutiveSamples;
        } else if (logical == 1) {
            consecutiveOn_ = 0; /* 明确是预警，不按连续时长升级 */
        } else if (++consecutiveOn_ >= kAlarmConsecutiveSamples && level_ != "alarm") {
            /* 旧固件：只有 buzzer 位，用连续响时长区分预警/报警 */
            level_ = "alarm";
            if (eventId_ != 0) {
                try {
                    repo_->updateLevel(eventId_, level_);
                } catch (const std::exception &e) {
                    LOG_WARN << "alarm: 升级事件等级失败: " << e.what();
                }
            }
        }
        return;
    }

    consecutiveOn_ = 0;
    if (lastOnMs_ > 0 && wallMs - lastOnMs_ >= static_cast<long long>(postSec_) * 1000) {
        endEvent(lastOnMs_);
    }
}

void AlarmService::beginEvent(const EnvPayload &env, long long wallMs,
                              const std::string &device,
                              const std::string &level)
{
    active_ = true;
    activeDevice_ = device;
    eventStartMs_ = wallMs;
    lastOnMs_ = wallMs;
    consecutiveOn_ = 1;
    level_ = level;
    eventEnv_ = env;

    if (repo_ == nullptr) {
        return;
    }

    try {
        eventId_ = repo_->create("gas", level_, wallMs, env.tempCenti,
                                 env.humidityCenti, env.gasRaw, env.buzzer);
    } catch (const std::exception &e) {
        eventId_ = 0;
        LOG_WARN << "alarm: 创建事件失败: " << e.what();
        return;
    }

    lastEventId_ = eventId_;
    LOG_INFO << "alarm: 事件 #" << eventId_ << " 开始（gasRaw=" << env.gasRaw << "）";

    captureSnapshots(eventId_, device);
}

void AlarmService::endEvent(long long endedAtMs)
{
    if (eventId_ != 0) {
        try {
            repo_->finish(eventId_, endedAtMs, level_);
            lastEventId_ = eventId_;
            lastEndedMs_ = endedAtMs;
            LOG_INFO << "alarm: 事件 #" << eventId_ << " 结束（" << level_ << "）";
        } catch (const std::exception &e) {
            LOG_WARN << "alarm: 结束事件失败: " << e.what();
        }
    }

    active_ = false;
    activeDevice_.clear();
    eventId_ = 0;
    eventStartMs_ = 0;
    lastOnMs_ = 0;
    consecutiveOn_ = 0;
    level_ = "warn";
}

void AlarmService::captureSnapshots(long long eventId, const std::string &device)
{
    std::string thermalFile;
    std::string snapshotFile;

    auto registry = globalDeviceRegistry();
    auto ctx = (registry != nullptr) ? registry->find(device) : nullptr;

    if (ctx && ctx->thermal) {
        if (auto frame = ctx->thermal->latest()) {
            thermalFile = "evt_" + std::to_string(eventId) + "_thermal.bin";
            if (!writeFile(eventsDir_ / thermalFile, frame->data(), frame->size())) {
                thermalFile.clear();
            }
        }
    }

    if (ctx && ctx->camera) {
        if (auto jpeg = ctx->camera->latestFrame()) {
            snapshotFile = "evt_" + std::to_string(eventId) + ".jpg";
            if (!writeFile(eventsDir_ / snapshotFile, jpeg->data(), jpeg->size())) {
                snapshotFile.clear();
            }
        }
    }

    if (!thermalFile.empty() || !snapshotFile.empty()) {
        try {
            repo_->setFiles(eventId, thermalFile, snapshotFile);
        } catch (const std::exception &e) {
            LOG_WARN << "alarm: 保存快照信息失败: " << e.what();
        }
    }
}

std::optional<long long> AlarmService::eventCovering(long long startMs,
                                                     long long endMs) const
{
    if (repo_ == nullptr) {
        return std::nullopt;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    // 保护窗口 = [start-pre, (ended 或现在)+post]；ended_at_ms=0 表示仍在进行，右侧视为无限。
    try {
        return repo_->findCovering(static_cast<long long>(preSec_) * 1000,
                                   static_cast<long long>(postSec_) * 1000,
                                   startMs, endMs);
    } catch (const std::exception &e) {
        LOG_WARN << "alarm: 查询保护窗口失败: " << e.what();
        return std::nullopt;
    }
}

Json::Value AlarmService::status() const
{
    std::lock_guard<std::mutex> lock(mutex_);

    Json::Value json;
    json["active"] = active_;
    json["device"] = activeDevice_;
    json["eventId"] = static_cast<Json::Int64>(active_ ? eventId_ : 0);
    json["level"] = level_;
    json["startedAtMs"] = static_cast<Json::Int64>(eventStartMs_);
    json["lastEventId"] = static_cast<Json::Int64>(lastEventId_);
    json["lastEndedAtMs"] = static_cast<Json::Int64>(lastEndedMs_);
    json["preSec"] = preSec_;
    json["postSec"] = postSec_;
    return json;
}

}  // namespace o431
