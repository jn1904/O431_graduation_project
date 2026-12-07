#include "ThermalService.h"

#include <cstring>

#include "AlarmService.h"
#include "TelemetryFrame.h"
#include "TelemetryStore.h"

namespace o431 {

namespace {

/** 在线判定：超过这个时间没收到热成像帧就算离线 */
constexpr long long kOnlineThresholdMs = 3000;

long long nowWallMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

}  // namespace

void ThermalService::onThermal(const char *data, std::size_t len,
                               uint16_t session, uint32_t tsMs)
{
    if (data == nullptr || len != kThermalBytes) {
        return;   /* 长度不对直接丢，不让脏数据污染缓存 */
    }

    const auto now = std::chrono::steady_clock::now();
    const long long wall = nowWallMs();

    {
        std::lock_guard<std::mutex> lock(mutex_);

        /* 设备重启会换 session，时间戳也随之归零 —— 这里跟着重置统计口径 */
        if (session_ != session) {
            session_ = session;
            fpsStart_ = now;
            fpsFrames_ = 0;
            fps_ = 0.0;
        }

        /* 存成"带头的一整帧"，前端两种来源（latest 和 live）可以用同一个解析器 */
        const std::string frame =
            buildFrame(FrameType::Thermal, 0, session, tsMs,
                       std::string_view(data, len));
        latest_.assign(frame.begin(), frame.end());
        hasThermal_ = true;
        tsMs_ = tsMs;
        lastWallMs_ = wall;

        if (fpsStart_.time_since_epoch().count() == 0) {
            fpsStart_ = now;
            fpsFrames_ = 0;
        }
        ++fpsFrames_;
        const long long elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - fpsStart_).count();
        if (elapsed >= 1000) {
            fps_ = static_cast<double>(fpsFrames_) * 1000.0 / static_cast<double>(elapsed);
            fpsStart_ = now;
            fpsFrames_ = 0;
        }
    }

    /* 落盘（7 天留存）——放在锁外，避免文件 IO 挡住状态查询 */
    if (auto store = globalTelemetryStore()) {
        store->writeThermal(session, tsMs, std::string_view(data, len), wall);
    }
}

void ThermalService::onEnv(std::string_view payload, uint16_t session, uint32_t tsMs)
{
    const long long wall = nowWallMs();
    const EnvPayload parsed = parseEnv(payload);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        env_ = parsed;
        envTsMs_ = tsMs;
        envWallMs_ = wall;
        hasEnv_ = true;
    }

    /* 落盘 + 报警事件检测（都在锁外：AlarmService 会反过来读 latest()） */
    if (auto store = globalTelemetryStore()) {
        store->writeEnv(session, tsMs, payload, wall);
    }
    if (auto alarm = globalAlarmService()) {
        alarm->onEnv(parsed, wall, device_);
    }
}

std::optional<std::vector<char>> ThermalService::latest() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!hasThermal_) {
        return std::nullopt;
    }
    return latest_;
}

Json::Value ThermalService::status() const
{
    std::lock_guard<std::mutex> lock(mutex_);

    const long long wall = nowWallMs();

    Json::Value json;
    json["device"] = device_;
    json["hasFrame"] = hasThermal_;
    json["online"] = hasThermal_ && (wall - lastWallMs_ < kOnlineThresholdMs);
    // 纯网关（无热成像）时环境帧也能证明在线，单独暴露 envOnline 供设备列表判断整机在线。
    json["envOnline"] = hasEnv_ && (wall - envWallMs_ < kOnlineThresholdMs);
    json["fps"] = fps_;
    json["session"] = static_cast<Json::UInt>(session_);
    json["timestampMs"] = static_cast<Json::UInt>(tsMs_);
    json["frameSize"] = static_cast<Json::UInt>(hasThermal_ ? kThermalBytes : 0);
    json["lastFrameAgoMs"] =
        static_cast<Json::Int64>(hasThermal_ ? (wall - lastWallMs_) : -1);
    json["cols"] = kThermalCols;
    json["rows"] = kThermalRows;

    Json::Value env;
    env["available"] = hasEnv_;
    if (hasEnv_) {
        env["temp"] = static_cast<double>(env_.tempCenti) / 100.0;
        env["humidity"] = static_cast<double>(env_.humidityCenti) / 100.0;
        env["gasRaw"] = static_cast<Json::UInt>(env_.gasRaw);
        env["buzzer"] = static_cast<Json::UInt>(env_.buzzer);
        env["ageMs"] = static_cast<Json::Int64>(wall - envWallMs_);
        env["timestampMs"] = static_cast<Json::UInt>(envTsMs_);
    }
    json["env"] = env;

    return json;
}

uint16_t ThermalService::session() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return session_;
}

}  // namespace o431
