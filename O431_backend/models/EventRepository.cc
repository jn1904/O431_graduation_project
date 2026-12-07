#include "EventRepository.h"

#include <drogon/orm/Field.h>
#include <drogon/orm/Result.h>
#include <drogon/orm/Row.h>

#include <memory>
#include <sstream>
#include <utility>

namespace o431 {

namespace {
constexpr const char *kColumns =
    "id, type, level, started_at_ms, ended_at_ms, temp_centi, humidity_centi,"
    " gas_raw, buzzer, thermal_file, snapshot_file, note";
}

Json::Value AlarmEvent::toJson() const
{
    Json::Value json;
    json["id"] = static_cast<Json::Int64>(id);
    json["type"] = type;
    json["level"] = level;
    json["startedAtMs"] = static_cast<Json::Int64>(startedAtMs);
    json["endedAtMs"] = static_cast<Json::Int64>(endedAtMs);
    json["ongoing"] = (endedAtMs == 0);
    json["temp"] = static_cast<double>(tempCenti) / 100.0;
    json["humidity"] = static_cast<double>(humidityCenti) / 100.0;
    json["gasRaw"] = gasRaw;
    json["buzzer"] = buzzer;
    json["thermalFile"] = thermalFile;
    json["snapshotFile"] = snapshotFile;
    json["note"] = note;

    /* note 里如果是 JSON（跌倒事件会写检测详情），额外展开成 detail */
    if (!note.empty() && note.front() == '{') {
        Json::CharReaderBuilder builder;
        std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
        Json::Value detail;
        std::string err;
        std::istringstream stream(note);
        if (reader->parse(note.data(), note.data() + note.size(), &detail, &err) &&
            detail.isObject()) {
            json["detail"] = detail;
        }
    }
    if (!snapshotFile.empty()) {
        json["snapshotUrl"] = "/api/events/" + std::to_string(id) + "/snapshot";
    }
    if (!thermalFile.empty()) {
        json["thermalUrl"] = "/api/events/" + std::to_string(id) + "/thermal";
    }
    return json;
}

EventRepository::EventRepository(drogon::orm::DbClientPtr db) : db_(std::move(db))
{
}

void EventRepository::ensureSchema()
{
    db_->execSqlSync(
        "CREATE TABLE IF NOT EXISTS alarm_events ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  type TEXT NOT NULL DEFAULT 'gas',"
        "  level TEXT NOT NULL DEFAULT 'warn',"
        "  started_at_ms INTEGER NOT NULL,"
        "  ended_at_ms INTEGER NOT NULL DEFAULT 0,"
        "  temp_centi INTEGER NOT NULL DEFAULT 0,"
        "  humidity_centi INTEGER NOT NULL DEFAULT 0,"
        "  gas_raw INTEGER NOT NULL DEFAULT 0,"
        "  buzzer INTEGER NOT NULL DEFAULT 0,"
        "  thermal_file TEXT NOT NULL DEFAULT '',"
        "  snapshot_file TEXT NOT NULL DEFAULT '',"
        "  note TEXT NOT NULL DEFAULT ''"
        ")");
    db_->execSqlSync(
        "CREATE INDEX IF NOT EXISTS idx_alarm_events_started"
        " ON alarm_events(started_at_ms)");
}

AlarmEvent EventRepository::fromRow(const drogon::orm::Row &row) const
{
    AlarmEvent ev;
    ev.id = row["id"].as<long long>();
    ev.type = row["type"].as<std::string>();
    ev.level = row["level"].as<std::string>();
    ev.startedAtMs = row["started_at_ms"].as<long long>();
    ev.endedAtMs = row["ended_at_ms"].as<long long>();
    ev.tempCenti = row["temp_centi"].as<int>();
    ev.humidityCenti = row["humidity_centi"].as<int>();
    ev.gasRaw = row["gas_raw"].as<int>();
    ev.buzzer = row["buzzer"].as<int>();
    ev.thermalFile = row["thermal_file"].as<std::string>();
    ev.snapshotFile = row["snapshot_file"].as<std::string>();
    ev.note = row["note"].as<std::string>();
    return ev;
}

long long EventRepository::create(const std::string &type,
                                  const std::string &level,
                                  long long startedAtMs,
                                  int tempCenti,
                                  int humidityCenti,
                                  int gasRaw,
                                  int buzzer)
{
    auto result = db_->execSqlSync(
        "INSERT INTO alarm_events(type, level, started_at_ms, temp_centi,"
        " humidity_centi, gas_raw, buzzer) VALUES(?, ?, ?, ?, ?, ?, ?)",
        type, level, startedAtMs, tempCenti, humidityCenti, gasRaw, buzzer);
    return static_cast<long long>(result.insertId());
}

void EventRepository::updateLevel(long long id, const std::string &level)
{
    db_->execSqlSync("UPDATE alarm_events SET level = ? WHERE id = ?", level, id);
}

void EventRepository::setFiles(long long id, const std::string &thermalFile,
                               const std::string &snapshotFile)
{
    db_->execSqlSync(
        "UPDATE alarm_events SET thermal_file = ?, snapshot_file = ? WHERE id = ?",
        thermalFile, snapshotFile, id);
}

void EventRepository::setNote(long long id, const std::string &note)
{
    db_->execSqlSync("UPDATE alarm_events SET note = ? WHERE id = ?", note, id);
}

void EventRepository::finish(long long id, long long endedAtMs,
                             const std::string &level)
{
    db_->execSqlSync(
        "UPDATE alarm_events SET ended_at_ms = ?, level = ? WHERE id = ?",
        endedAtMs, level, id);
}

std::optional<AlarmEvent> EventRepository::findById(long long id)
{
    auto result = db_->execSqlSync(
        std::string("SELECT ") + kColumns + " FROM alarm_events WHERE id = ? LIMIT 1", id);
    if (result.size() == 0) {
        return std::nullopt;
    }
    return fromRow(result[0]);
}

std::optional<long long> EventRepository::findCovering(long long preMs, long long postMs,
                                                      long long startMs, long long endMs)
{
    auto result = db_->execSqlSync(
        "SELECT id FROM alarm_events"
        " WHERE started_at_ms - ? <= ?"
        " AND (ended_at_ms = 0 OR ended_at_ms + ? >= ?)"
        " ORDER BY id DESC LIMIT 1",
        preMs, endMs, postMs, startMs);
    if (result.size() == 0) {
        return std::nullopt;
    }
    return result[0]["id"].as<long long>();
}

std::vector<AlarmEvent> EventRepository::list(int limit, const std::string &type)
{
    const auto collect = [this](const drogon::orm::Result &result) {
        std::vector<AlarmEvent> events;
        events.reserve(result.size());
        for (const auto &row : result) {
            events.push_back(fromRow(row));
        }
        return events;
    };

    if (type.empty()) {
        return collect(db_->execSqlSync(
            std::string("SELECT ") + kColumns +
                " FROM alarm_events ORDER BY started_at_ms DESC, id DESC LIMIT ?",
            limit));
    }

    return collect(db_->execSqlSync(
        std::string("SELECT ") + kColumns +
            " FROM alarm_events WHERE type = ?"
            " ORDER BY started_at_ms DESC, id DESC LIMIT ?",
        type, limit));
}

std::vector<AlarmEvent> EventRepository::listOlderThan(long long cutoffMs, int limit)
{
    auto result = db_->execSqlSync(
        std::string("SELECT ") + kColumns +
            " FROM alarm_events WHERE started_at_ms < ?"
            " ORDER BY started_at_ms ASC LIMIT ?",
        cutoffMs, limit);
    std::vector<AlarmEvent> events;
    events.reserve(result.size());
    for (const auto &row : result) {
        events.push_back(fromRow(row));
    }
    return events;
}

std::vector<AlarmEvent> EventRepository::listOldest(int limit)
{
    auto result = db_->execSqlSync(
        std::string("SELECT ") + kColumns +
            " FROM alarm_events ORDER BY started_at_ms ASC, id ASC LIMIT ?",
        limit);
    std::vector<AlarmEvent> events;
    events.reserve(result.size());
    for (const auto &row : result) {
        events.push_back(fromRow(row));
    }
    return events;
}

bool EventRepository::remove(long long id)
{
    auto result = db_->execSqlSync("DELETE FROM alarm_events WHERE id = ?", id);
    return result.affectedRows() > 0;
}

int EventRepository::closeOpenEvents()
{
    auto result = db_->execSqlSync(
        "UPDATE alarm_events SET ended_at_ms = started_at_ms WHERE ended_at_ms = 0");
    return static_cast<int>(result.affectedRows());
}

}  // namespace o431
