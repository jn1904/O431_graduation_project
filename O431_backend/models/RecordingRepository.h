#pragma once

#include <drogon/orm/DbClient.h>

#include <optional>
#include <string>
#include <vector>

#include "Recording.h"

namespace o431 {

class RecordingRepository {
  public:
    explicit RecordingRepository(drogon::orm::DbClientPtr db);

    void ensureSchema();

    std::vector<Recording> list();
    std::optional<Recording> findById(long long id);

    Recording create(const std::string &name,
                     const std::string &file,
                     int fps,
                     long long frameCount,
                     long long sizeBytes,
                     long long durationMs,
                     long long startedAtMs,
                     long long endedAtMs,
                     const std::string &kind,
                     bool pinned,
                     long long eventId);

    /* 留存清理用：普通（非报警）且开始时间早于 cutoff 的录像 */
    std::vector<Recording> listUnpinnedOlderThan(long long cutoffMs, int limit = 500);

    /* 磁盘告警兜底：最旧的普通录像（不管年龄） */
    std::vector<Recording> listUnpinnedOldest(int limit = 100);

    std::vector<Recording> listByEvent(long long eventId);
    long long sumPinnedBytes();
    bool existsByFile(const std::string &file);

    bool remove(long long id);
    long long removeByEvent(long long eventId);

  private:
    Recording fromRow(const drogon::orm::Row &row) const;
    void migrate();

    drogon::orm::DbClientPtr db_;
};

}  // namespace o431
