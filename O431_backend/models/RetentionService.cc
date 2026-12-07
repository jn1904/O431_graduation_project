#include "RetentionService.h"

#include <drogon/drogon.h>

#include <algorithm>
#include <chrono>
#include <system_error>
#include <utility>

#include "AlarmService.h"
#include "TelemetryStore.h"

namespace o431 {

namespace {

constexpr auto kCleanupInterval = std::chrono::minutes(10);

long long nowWallMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

}  // namespace

RetentionService::RetentionService(StorageConfig cfg,
                                   std::shared_ptr<RecordingRepository> recordings,
                                   std::shared_ptr<EventRepository> events)
    : cfg_(std::move(cfg)), recordings_(std::move(recordings)), events_(std::move(events))
{
    std::error_code ec;
    std::filesystem::create_directories(cfg_.recordingsDir, ec);
    std::filesystem::create_directories(cfg_.eventsDir(), ec);
    std::filesystem::create_directories(cfg_.dataDir, ec);
    std::filesystem::create_directories(cfg_.thermalDir(), ec);
    std::filesystem::create_directories(cfg_.envDir(), ec);
}

RetentionService::~RetentionService()
{
    stop();
}

void RetentionService::start()
{
    if (worker_.joinable()) {
        return;
    }
    stop_ = false;
    worker_ = std::thread([this]() {
        while (!stop_.load()) {
            runOnce();
            std::unique_lock<std::mutex> lock(waitMutex_);
            cv_.wait_for(lock, kCleanupInterval, [this]() { return stop_.load(); });
        }
    });
}

void RetentionService::stop()
{
    stop_ = true;
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void RetentionService::runOnce()
{
    std::lock_guard<std::mutex> runLock(runMutex_);

    lastDeletedRecordings_ = 0;
    lastDeletedEvents_ = 0;
    lastFreedBytes_ = 0;

    try {
        purgeVideo();
        purgeTelemetry();
        purgeEventsByAge();
        enforceAlarmQuota();
        enforceDiskGuard();
    } catch (const std::exception &e) {
        LOG_ERROR << "retention: 清理过程中出错: " << e.what();
    }

    std::lock_guard<std::mutex> lock(statusMutex_);
    lastRunMs_ = nowWallMs();
}

void RetentionService::purgeVideo()
{
    const long long cutoff =
        nowWallMs() - static_cast<long long>(cfg_.videoRetentionHours) * 3600LL * 1000LL;
    const auto old = recordings_->listUnpinnedOlderThan(cutoff);
    for (const auto &rec : old) {
        deleteRecording(rec);
    }
    if (!old.empty()) {
        LOG_INFO << "retention: 删除 " << old.size() << " 段过期普通录像";
    }

    /* 崩溃/重启留下的未入库分段（不在 DB 里），按同样的年龄规则清掉 */
    removeOrphanFiles(static_cast<long long>(cfg_.videoRetentionHours) * 3600LL * 1000LL);
}

// 删除录像目录里没写进 SQLite 的 .mjpeg/.mp4 文件，只处理足够旧的，避免误删正在录制/转码的分段。
long long RetentionService::removeOrphanFiles(long long minAgeMs)
{
    std::error_code ec;
    if (!std::filesystem::exists(cfg_.recordingsDir, ec)) {
        return 0;
    }

    long long freed = 0;

    for (const auto &entry : std::filesystem::directory_iterator(cfg_.recordingsDir, ec)) {
        if (ec || !entry.is_regular_file()) {
            continue;
        }
        const auto &path = entry.path();
        const auto ext = path.extension();
        if (ext != ".mjpeg" && ext != ".mp4") {
            continue;
        }

        std::error_code timeEc;
        const auto ftime = std::filesystem::last_write_time(path, timeEc);
        if (timeEc) {
            continue;
        }
        /* file_time_type 与 system_clock 的纪元不同，这里用相对 now 的差值比较 */
        const auto ageMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::filesystem::file_time_type::clock::now() - ftime)
                               .count();
        if (ageMs < minAgeMs) {
            continue;
        }

        if (recordings_->existsByFile(path.filename().string())) {
            continue;
        }

        std::error_code sizeEc;
        const auto size = std::filesystem::file_size(path, sizeEc);
        std::error_code delEc;
        if (std::filesystem::remove(path, delEc)) {
            if (!sizeEc) {
                freed += static_cast<long long>(size);
            }
        }
    }

    if (freed > 0) {
        lastFreedBytes_ += freed;
        LOG_INFO << "retention: 清理未入库的录像文件 " << freed << " B";
    }
    return freed;
}

void RetentionService::purgeTelemetry()
{
    if (auto store = globalTelemetryStore()) {
        store->purgeOlderThanHours(cfg_.telemetryRetentionDays * 24);
    }
}

void RetentionService::purgeEventsByAge()
{
    if (cfg_.alarmRetentionDays <= 0) {
        return; /* 永久保留 */
    }
    const long long cutoff = nowWallMs() - static_cast<long long>(cfg_.alarmRetentionDays) *
                                               24LL * 3600LL * 1000LL;
    const auto old = events_->listOlderThan(cutoff);
    for (const auto &ev : old) {
        deleteEvent(ev);
    }
}

void RetentionService::enforceAlarmQuota()
{
    if (cfg_.alarmQuotaBytes <= 0) {
        return;
    }

    long long pinned = recordings_->sumPinnedBytes();
    if (pinned <= cfg_.alarmQuotaBytes) {
        return;
    }

    LOG_WARN << "retention: 报警片段 " << pinned << " B 超过配额 " << cfg_.alarmQuotaBytes
             << " B，开始淘汰最旧事件";

    const auto oldest = events_->listOldest(100);
    for (const auto &ev : oldest) {
        if (recordings_->sumPinnedBytes() <= cfg_.alarmQuotaBytes) {
            break;
        }
        deleteEvent(ev);
    }
}

bool RetentionService::diskLow(const std::filesystem::path &dir, int *freePercent) const
{
    std::error_code ec;
    const auto info = std::filesystem::space(dir, ec);
    if (ec || info.capacity == 0) {
        return false;
    }
    const int pct = static_cast<int>(info.available * 100 / info.capacity);
    if (freePercent != nullptr) {
        *freePercent = pct;
    }
    return pct < cfg_.minFreePercent;
}

void RetentionService::enforceDiskGuard()
{
    int recFree = 100;
    int dataFree = 100;
    diskLow(cfg_.recordingsDir, &recFree);
    diskLow(cfg_.dataDir, &dataFree);

    if (recFree >= cfg_.minFreePercent && dataFree >= cfg_.minFreePercent) {
        return;
    }

    LOG_WARN << "retention: 磁盘余量不足（recordings " << recFree << "%, data "
             << dataFree << "%），开始兜底清理";

    /* 先删普通录像（最旧优先），必要时再删最旧报警事件 */
    for (int i = 0; i < 200; ++i) {
        diskLow(cfg_.recordingsDir, &recFree);
        diskLow(cfg_.dataDir, &dataFree);
        if (recFree >= cfg_.minFreePercent && dataFree >= cfg_.minFreePercent) {
            return;
        }

        const auto victims = recordings_->listUnpinnedOldest(50);
        if (!victims.empty()) {
            deleteRecording(victims.front());
            continue;
        }

        /* 未入库的孤儿分段：至少 15 分钟（或两个分段周期）没动过才删 */
        const long long orphanMinAge =
            std::max<long long>(15LL * 60 * 1000, static_cast<long long>(cfg_.segmentSeconds) * 2000);
        if (removeOrphanFiles(orphanMinAge) > 0) {
            continue;
        }

        const auto events = events_->listOldest(1);
        if (!events.empty()) {
            deleteEvent(events.front());
            continue;
        }

        LOG_WARN << "retention: 已无可清理数据，停止兜底清理";
        return;
    }
}

void RetentionService::deleteRecording(const Recording &rec)
{
    std::error_code ec;
    std::filesystem::remove(cfg_.recordingsDir / rec.file, ec);
    recordings_->remove(rec.id);
    ++lastDeletedRecordings_;
    lastFreedBytes_ += rec.sizeBytes;
}

long long RetentionService::deleteEvent(const AlarmEvent &ev)
{
    long long freed = 0;

    for (const auto &rec : recordings_->listByEvent(ev.id)) {
        std::error_code ec;
        std::filesystem::remove(cfg_.recordingsDir / rec.file, ec);
        freed += rec.sizeBytes;
        recordings_->remove(rec.id);
    }
    recordings_->removeByEvent(ev.id);

    const auto removeEventFile = [&](const std::string &name) {
        if (name.empty()) {
            return;
        }
        std::error_code sizeEc;
        const auto path = cfg_.eventsDir() / name;
        const auto size = std::filesystem::file_size(path, sizeEc);
        if (!sizeEc) {
            freed += static_cast<long long>(size);
        }
        std::error_code ec;
        std::filesystem::remove(path, ec);
    };

    removeEventFile(ev.thermalFile);
    removeEventFile(ev.snapshotFile);

    events_->remove(ev.id);
    ++lastDeletedEvents_;
    lastFreedBytes_ += freed;
    return freed;
}

bool RetentionService::deleteEventById(long long id)
{
    std::lock_guard<std::mutex> runLock(runMutex_);
    auto ev = events_->findById(id);
    if (!ev.has_value()) {
        return false;
    }
    deleteEvent(*ev);
    return true;
}

Json::Value RetentionService::status() const
{
    Json::Value json;

    auto dirStatus = [](const std::filesystem::path &dir) {
        Json::Value out;
        std::error_code ec;
        const auto info = std::filesystem::space(dir, ec);
        out["path"] = dir.string();
        if (ec) {
            out["error"] = ec.message();
            return out;
        }
        out["capacityBytes"] = static_cast<Json::Int64>(info.capacity);
        out["availableBytes"] = static_cast<Json::Int64>(info.available);
        out["freePercent"] = static_cast<int>(info.available * 100 / info.capacity);
        return out;
    };

    json["videoRetentionHours"] = cfg_.videoRetentionHours;
    json["telemetryRetentionDays"] = cfg_.telemetryRetentionDays;
    json["alarmRetentionDays"] = cfg_.alarmRetentionDays;
    json["alarmQuotaBytes"] = static_cast<Json::Int64>(cfg_.alarmQuotaBytes);
    json["minFreePercent"] = cfg_.minFreePercent;
    json["segmentSeconds"] = cfg_.segmentSeconds;
    json["autoRecord"] = cfg_.autoRecord;
    json["recordings"] = dirStatus(cfg_.recordingsDir);
    json["data"] = dirStatus(cfg_.dataDir);

    std::lock_guard<std::mutex> lock(statusMutex_);
    json["lastRunAt"] = static_cast<Json::Int64>(lastRunMs_);
    json["lastDeletedRecordings"] = static_cast<Json::Int64>(lastDeletedRecordings_);
    json["lastDeletedEvents"] = static_cast<Json::Int64>(lastDeletedEvents_);
    json["lastFreedBytes"] = static_cast<Json::Int64>(lastFreedBytes_);

    if (auto store = globalTelemetryStore()) {
        json["telemetry"] = store->status();
    }
    if (auto alarm = globalAlarmService()) {
        json["alarm"] = alarm->status();
    }
    return json;
}

}  // namespace o431
