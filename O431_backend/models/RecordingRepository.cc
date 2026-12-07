#include "RecordingRepository.h"

#include <drogon/drogon.h>
#include <drogon/orm/Field.h>
#include <drogon/orm/Result.h>
#include <drogon/orm/Row.h>

#include <set>
#include <string>
#include <utility>

namespace o431 {

namespace {
constexpr const char *kColumns =
    "id, name, file, frame_count, fps, size_bytes, duration_ms, created_at,"
    " started_at_ms, ended_at_ms, kind, pinned, event_id";
}

RecordingRepository::RecordingRepository(drogon::orm::DbClientPtr db) : db_(std::move(db))
{
}

void RecordingRepository::ensureSchema()
{
    db_->execSqlSync(
        "CREATE TABLE IF NOT EXISTS recordings ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  name TEXT NOT NULL,"
        "  file TEXT NOT NULL,"
        "  frame_count INTEGER NOT NULL DEFAULT 0,"
        "  fps INTEGER NOT NULL DEFAULT 30,"
        "  size_bytes INTEGER NOT NULL DEFAULT 0,"
        "  duration_ms INTEGER NOT NULL DEFAULT 0,"
        "  created_at TEXT NOT NULL DEFAULT (datetime('now','localtime')),"
        "  started_at_ms INTEGER NOT NULL DEFAULT 0,"
        "  ended_at_ms INTEGER NOT NULL DEFAULT 0,"
        "  kind TEXT NOT NULL DEFAULT 'video',"
        "  pinned INTEGER NOT NULL DEFAULT 0,"
        "  event_id INTEGER NOT NULL DEFAULT 0"
        ")");
    migrate();
}

void RecordingRepository::migrate()
{
    std::set<std::string> columns;
    try {
        const auto info = db_->execSqlSync("PRAGMA table_info(recordings)");
        for (const auto &row : info) {
            columns.insert(row["name"].as<std::string>());
        }
    } catch (const std::exception &e) {
        LOG_WARN << "recordings: 读取表结构失败: " << e.what();
        return;
    }

    const auto addColumn = [&](const char *name, const char *decl) {
        if (columns.count(name) != 0) {
            return;
        }
        try {
            db_->execSqlSync(std::string("ALTER TABLE recordings ADD COLUMN ") + decl);
            LOG_INFO << "recordings: 迁移新增列 " << name;
        } catch (const std::exception &e) {
            LOG_WARN << "recordings: 新增列 " << name << " 失败: " << e.what();
        }
    };

    addColumn("started_at_ms", "started_at_ms INTEGER NOT NULL DEFAULT 0");
    addColumn("ended_at_ms", "ended_at_ms INTEGER NOT NULL DEFAULT 0");
    addColumn("kind", "kind TEXT NOT NULL DEFAULT 'video'");
    addColumn("pinned", "pinned INTEGER NOT NULL DEFAULT 0");
    addColumn("event_id", "event_id INTEGER NOT NULL DEFAULT 0");

    // 旧数据 started_at_ms 为 0 时用 created_at 补近似值，否则按时间清理永远碰不到它们。
    try {
        db_->execSqlSync(
            "UPDATE recordings SET started_at_ms = "
            "CAST(strftime('%s', created_at, 'utc') AS INTEGER) * 1000 "
            "WHERE started_at_ms = 0");
    } catch (const std::exception &) {
        /* created_at 不是可解析时间时保持 0，下次启动再试 */
    }
}

Recording RecordingRepository::fromRow(const drogon::orm::Row &row) const
{
    Recording rec;
    rec.id = row["id"].as<long long>();
    rec.name = row["name"].as<std::string>();
    rec.file = row["file"].as<std::string>();
    rec.frameCount = row["frame_count"].as<long long>();
    rec.fps = row["fps"].as<int>();
    rec.sizeBytes = row["size_bytes"].as<long long>();
    rec.durationMs = row["duration_ms"].as<long long>();
    rec.createdAt = row["created_at"].as<std::string>();
    rec.startedAtMs = row["started_at_ms"].as<long long>();
    rec.endedAtMs = row["ended_at_ms"].as<long long>();
    rec.kind = row["kind"].as<std::string>();
    rec.pinned = row["pinned"].as<int>() != 0;
    rec.eventId = row["event_id"].as<long long>();
    return rec;
}

std::vector<Recording> RecordingRepository::list()
{
    auto result = db_->execSqlSync(
        std::string("SELECT ") + kColumns + " FROM recordings ORDER BY id DESC");
    std::vector<Recording> recordings;
    recordings.reserve(result.size());
    for (const auto &row : result) {
        recordings.push_back(fromRow(row));
    }
    return recordings;
}

std::optional<Recording> RecordingRepository::findById(long long id)
{
    auto result = db_->execSqlSync(
        std::string("SELECT ") + kColumns + " FROM recordings WHERE id = ? LIMIT 1", id);
    if (result.size() == 0) {
        return std::nullopt;
    }
    return fromRow(result[0]);
}

Recording RecordingRepository::create(const std::string &name,
                                      const std::string &file,
                                      int fps,
                                      long long frameCount,
                                      long long sizeBytes,
                                      long long durationMs,
                                      long long startedAtMs,
                                      long long endedAtMs,
                                      const std::string &kind,
                                      bool pinned,
                                      long long eventId)
{
    auto result = db_->execSqlSync(
        "INSERT INTO recordings(name, file, frame_count, fps, size_bytes, duration_ms,"
        " started_at_ms, ended_at_ms, kind, pinned, event_id)"
        " VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
        name, file, frameCount, fps, sizeBytes, durationMs, startedAtMs, endedAtMs,
        kind, pinned ? 1 : 0, eventId);
    auto id = static_cast<long long>(result.insertId());
    auto rec = findById(id);
    return rec.value_or(Recording{});
}

std::vector<Recording> RecordingRepository::listUnpinnedOlderThan(long long cutoffMs,
                                                                  int limit)
{
    auto result = db_->execSqlSync(
        std::string("SELECT ") + kColumns +
            " FROM recordings WHERE pinned = 0 AND started_at_ms > 0"
            " AND started_at_ms < ? ORDER BY started_at_ms ASC LIMIT ?",
        cutoffMs, limit);
    std::vector<Recording> recordings;
    recordings.reserve(result.size());
    for (const auto &row : result) {
        recordings.push_back(fromRow(row));
    }
    return recordings;
}

std::vector<Recording> RecordingRepository::listUnpinnedOldest(int limit)
{
    auto result = db_->execSqlSync(
        std::string("SELECT ") + kColumns +
            " FROM recordings WHERE pinned = 0"
            " ORDER BY started_at_ms ASC, id ASC LIMIT ?",
        limit);
    std::vector<Recording> recordings;
    recordings.reserve(result.size());
    for (const auto &row : result) {
        recordings.push_back(fromRow(row));
    }
    return recordings;
}

std::vector<Recording> RecordingRepository::listByEvent(long long eventId)
{
    auto result = db_->execSqlSync(
        std::string("SELECT ") + kColumns +
            " FROM recordings WHERE event_id = ? ORDER BY started_at_ms ASC",
        eventId);
    std::vector<Recording> recordings;
    recordings.reserve(result.size());
    for (const auto &row : result) {
        recordings.push_back(fromRow(row));
    }
    return recordings;
}

long long RecordingRepository::sumPinnedBytes()
{
    auto result = db_->execSqlSync(
        "SELECT COALESCE(SUM(size_bytes), 0) AS total FROM recordings WHERE pinned = 1");
    if (result.size() == 0) {
        return 0;
    }
    return result[0]["total"].as<long long>();
}

bool RecordingRepository::existsByFile(const std::string &file)
{
    auto result = db_->execSqlSync(
        "SELECT 1 FROM recordings WHERE file = ? LIMIT 1", file);
    return result.size() > 0;
}

bool RecordingRepository::remove(long long id)
{
    auto result = db_->execSqlSync("DELETE FROM recordings WHERE id = ?", id);
    return result.affectedRows() > 0;
}

long long RecordingRepository::removeByEvent(long long eventId)
{
    auto result = db_->execSqlSync("DELETE FROM recordings WHERE event_id = ?", eventId);
    return static_cast<long long>(result.affectedRows());
}

}  // namespace o431
