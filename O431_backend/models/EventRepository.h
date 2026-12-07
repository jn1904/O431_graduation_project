#pragma once

#include <drogon/orm/DbClient.h>
#include <json/json.h>

#include <optional>
#include <string>
#include <vector>

namespace o431 {

/** 一次报警（目前来自 F407 的环境帧里 buzzer 位）。 */
struct AlarmEvent {
    long long id = 0;
    std::string type = "gas";
    std::string level = "warn";  // warn / alarm
    long long startedAtMs = 0;   // 服务器墙钟
    long long endedAtMs = 0;     // 0 = 仍在进行
    int tempCenti = 0;
    int humidityCenti = 0;
    int gasRaw = 0;
    int buzzer = 0;
    std::string thermalFile;   // 报警瞬间的热成像原始帧（相对文件名）
    std::string snapshotFile;  // 报警瞬间的相机 JPEG（相对文件名）
    std::string note;

    Json::Value toJson() const;
};

class EventRepository {
  public:
    explicit EventRepository(drogon::orm::DbClientPtr db);

    // 建表与索引（启动时调用）。
    void ensureSchema();

    long long create(const std::string &type,
                     const std::string &level,
                     long long startedAtMs,
                     int tempCenti,
                     int humidityCenti,
                     int gasRaw,
                     int buzzer);
    void updateLevel(long long id, const std::string &level);
    void setFiles(long long id, const std::string &thermalFile,
                  const std::string &snapshotFile);
    void setNote(long long id, const std::string &note);
    void finish(long long id, long long endedAtMs, const std::string &level);

    std::optional<AlarmEvent> findById(long long id);

    // 查找与 [startMs,endMs] 重叠的事件（含前后保护窗口）。
    std::optional<long long> findCovering(long long preMs, long long postMs,
                                          long long startMs, long long endMs);

    /** 按类型过滤（空 = 全部），type 例如 gas / fall。 */
    std::vector<AlarmEvent> list(int limit = 200, const std::string &type = "");
    std::vector<AlarmEvent> listOlderThan(long long cutoffMs, int limit = 500);
    std::vector<AlarmEvent> listOldest(int limit = 100);

    bool remove(long long id);

    /* 启动时收尾上次进程崩溃留下的 ended_at_ms=0 事件，避免永久 pin 录像 */
    int closeOpenEvents();

  private:
    AlarmEvent fromRow(const drogon::orm::Row &row) const;

    drogon::orm::DbClientPtr db_;
};

}  // namespace o431
