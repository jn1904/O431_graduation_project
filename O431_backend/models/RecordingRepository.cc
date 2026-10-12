#include "RecordingRepository.h"

#include <drogon/orm/Field.h>
#include <drogon/orm/Result.h>
#include <drogon/orm/Row.h>

#include <utility>

namespace o431 {

namespace {
constexpr const char *kColumns =
    "id, name, file, frame_count, fps, size_bytes, duration_ms, created_at";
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
        "  created_at TEXT NOT NULL DEFAULT (datetime('now','localtime'))"
        ")");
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
                                      long long durationMs)
{
    auto result = db_->execSqlSync(
        "INSERT INTO recordings(name, file, frame_count, fps, size_bytes, duration_ms)"
        " VALUES(?, ?, ?, ?, ?, ?)",
        name, file, frameCount, fps, sizeBytes, durationMs);
    auto id = static_cast<long long>(result.insertId());
    auto rec = findById(id);
    return rec.value_or(Recording{});
}

bool RecordingRepository::remove(long long id)
{
    auto result = db_->execSqlSync("DELETE FROM recordings WHERE id = ?", id);
    return result.affectedRows() > 0;
}

}  // namespace o431
