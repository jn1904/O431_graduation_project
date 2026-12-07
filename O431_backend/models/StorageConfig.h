#pragma once

// 存储 / 留存策略配置，全部可用 O431_* 环境变量覆盖（默认值见注释笔记）。
#include <cstdlib>
#include <filesystem>
#include <string>

namespace o431 {

struct StorageConfig {
    std::filesystem::path recordingsDir{"./recordings"};
    std::filesystem::path dataDir{"./data"};

    int videoRetentionHours = 24;
    int telemetryRetentionDays = 7;
    int alarmRetentionDays = 0;      /* 0 = 永久保留 */
    long long alarmQuotaBytes = 0;   /* 0 = 不限额 */
    int minFreePercent = 10;

    int segmentSeconds = 600;
    bool autoRecord = true;

    int alarmPreSec = 30;
    int alarmPostSec = 60;

    std::filesystem::path thermalDir() const { return dataDir / "thermal"; }
    std::filesystem::path envDir() const { return dataDir / "env"; }
    std::filesystem::path eventsDir() const { return recordingsDir / "events"; }
};

namespace detail {

inline std::string envStr(const char *name, const std::string &fallback)
{
    const char *v = std::getenv(name);
    return (v != nullptr && *v != '\0') ? std::string(v) : fallback;
}

inline int envInt(const char *name, int fallback)
{
    const char *v = std::getenv(name);
    if (v == nullptr || *v == '\0') {
        return fallback;
    }
    return std::atoi(v);
}

inline long long envLongLong(const char *name, long long fallback)
{
    const char *v = std::getenv(name);
    if (v == nullptr || *v == '\0') {
        return fallback;
    }
    return std::strtoll(v, nullptr, 10);
}

inline long long envGbToBytes(const char *name, long long fallbackGb)
{
    const long long gb = envLongLong(name, fallbackGb);
    return gb <= 0 ? 0 : gb * 1024LL * 1024LL * 1024LL;
}

}  // namespace detail

inline StorageConfig storageConfigFromEnv()
{
    StorageConfig cfg;
    cfg.recordingsDir = detail::envStr("O431_RECORDINGS_DIR", "./recordings");
    cfg.dataDir = detail::envStr("O431_DATA_DIR", "./data");

    cfg.videoRetentionHours = detail::envInt("O431_VIDEO_RETENTION_HOURS", 24);
    cfg.telemetryRetentionDays = detail::envInt("O431_TELEMETRY_RETENTION_DAYS", 7);
    cfg.alarmRetentionDays = detail::envInt("O431_ALARM_RETENTION_DAYS", 0);
    cfg.alarmQuotaBytes = detail::envGbToBytes("O431_ALARM_QUOTA_GB", 0);
    cfg.minFreePercent = detail::envInt("O431_DISK_MIN_FREE_PCT", 10);

    cfg.segmentSeconds = detail::envInt("O431_RECORDING_SEGMENT_SEC", 600);
    cfg.autoRecord = detail::envInt("O431_RECORD_AUTO", 1) != 0;

    cfg.alarmPreSec = detail::envInt("O431_ALARM_PRE_SEC", 30);
    cfg.alarmPostSec = detail::envInt("O431_ALARM_POST_SEC", 60);

    if (cfg.videoRetentionHours < 1) {
        cfg.videoRetentionHours = 1;
    }
    if (cfg.telemetryRetentionDays < 1) {
        cfg.telemetryRetentionDays = 1;
    }
    if (cfg.alarmRetentionDays < 0) {
        cfg.alarmRetentionDays = 0;
    }
    if (cfg.minFreePercent < 0) {
        cfg.minFreePercent = 0;
    }
    if (cfg.minFreePercent > 90) {
        cfg.minFreePercent = 90;
    }
    if (cfg.segmentSeconds < 30) {
        cfg.segmentSeconds = 30;
    }
    if (cfg.alarmPreSec < 0) {
        cfg.alarmPreSec = 0;
    }
    if (cfg.alarmPostSec < 0) {
        cfg.alarmPostSec = 0;
    }
    return cfg;
}

}  // namespace o431
