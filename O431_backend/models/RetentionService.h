#pragma once

#include <json/json.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>

#include "EventRepository.h"
#include "RecordingRepository.h"
#include "StorageConfig.h"

namespace o431 {

// 留存清理：每 10 分钟按年龄/配额/磁盘余量清理普通录像、遥测归档与报警事件。
class RetentionService {
  public:
    RetentionService(StorageConfig cfg,
                     std::shared_ptr<RecordingRepository> recordings,
                     std::shared_ptr<EventRepository> events);
    ~RetentionService();

    RetentionService(const RetentionService &) = delete;
    RetentionService &operator=(const RetentionService &) = delete;

    void start();
    void stop();

    /** 同步执行一轮清理（线程内部与 API 删除事件共用同一把锁）。 */
    void runOnce();

    /** 删除一个报警事件及其关联录像/快照文件。 */
    bool deleteEventById(long long id);

    const StorageConfig &config() const
    {
        return cfg_;
    }

    Json::Value status() const;

  private:
    void purgeVideo();
    void purgeTelemetry();
    void purgeEventsByAge();
    void enforceAlarmQuota();
    void enforceDiskGuard();

    void deleteRecording(const Recording &rec);
    long long deleteEvent(const AlarmEvent &ev);  /* 返回释放的字节数 */
    long long removeOrphanFiles(long long minAgeMs);
    bool diskLow(const std::filesystem::path &dir, int *freePercent) const;

    StorageConfig cfg_;
    std::shared_ptr<RecordingRepository> recordings_;
    std::shared_ptr<EventRepository> events_;

    std::thread worker_;
    std::condition_variable cv_;
    std::mutex waitMutex_;
    std::atomic<bool> stop_{false};

    mutable std::mutex statusMutex_;
    std::mutex runMutex_;

    long long lastRunMs_ = 0;
    long long lastDeletedRecordings_ = 0;
    long long lastDeletedEvents_ = 0;
    long long lastFreedBytes_ = 0;
};

inline std::shared_ptr<RetentionService> &globalRetentionService()
{
    static std::shared_ptr<RetentionService> instance;
    return instance;
}

}  // namespace o431
