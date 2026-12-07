#include "TelemetryStore.h"

#include <drogon/drogon.h>

#include <chrono>
#include <cstdint>
#include <ctime>
#include <system_error>
#include <vector>

namespace o431 {

namespace {

#pragma pack(push, 1)
struct RecordHeader {
    uint64_t wallMs;
    uint16_t session;
    uint32_t tsMs;
    uint16_t len;
};
#pragma pack(pop)
static_assert(sizeof(RecordHeader) == 16, "RecordHeader 必须是 16 字节");

int hourKey(long long wallMs)
{
    const std::time_t sec = static_cast<std::time_t>(wallMs / 1000);
    std::tm tm{};
    localtime_r(&sec, &tm);
    return (tm.tm_year + 1900) * 1000000 + (tm.tm_mon + 1) * 10000 + tm.tm_mday * 100 +
           tm.tm_hour;
}

std::string hourFile(long long wallMs, const char *prefix)
{
    const std::time_t sec = static_cast<std::time_t>(wallMs / 1000);
    std::tm tm{};
    localtime_r(&sec, &tm);
    char buf[64];
    std::strftime(buf, sizeof(buf), "%Y%m%d-%H", &tm);
    return std::string(prefix) + "/" + buf + ".bin";
}

}  // namespace

TelemetryStore::TelemetryStore(std::filesystem::path dataDir)
    : dataDir_(std::move(dataDir))
{
}

const char *TelemetryStore::nameFor(Kind kind) const
{
    return kind == Kind::Thermal ? "thermal" : "env";
}

std::filesystem::path TelemetryStore::dirFor(Kind kind) const
{
    return dataDir_ / nameFor(kind);
}

bool TelemetryStore::ensureFileLocked(Kind kind, long long wallMs)
{
    const int hour = hourKey(wallMs);

    int &currentHour = (kind == Kind::Thermal) ? thermalHour_ : envHour_;
    std::ofstream &stream = (kind == Kind::Thermal) ? thermal_ : env_;
    std::string &currentFile = (kind == Kind::Thermal) ? thermalFile_ : envFile_;

    if (stream.is_open() && currentHour == hour) {
        return true;
    }

    if (stream.is_open()) {
        stream.flush();
        stream.close();
    }

    const auto dir = dirFor(kind);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        if (!errorLogged_) {
            LOG_WARN << "telemetry store: 创建目录失败 " << dir << ": " << ec.message();
            errorLogged_ = true;
        }
        return false;
    }

    /* hourFile 返回 "/YYYYMMDD-HH.bin"，这里只取文件名部分。 */
    const std::string base = hourFile(wallMs, "");
    currentFile = (dir / base.substr(1)).string();

    stream.open(currentFile, std::ios::binary | std::ios::app);
    if (!stream.is_open()) {
        if (!errorLogged_) {
            LOG_WARN << "telemetry store: 打开归档失败 " << currentFile;
            errorLogged_ = true;
        }
        currentHour = -1;
        return false;
    }

    currentHour = hour;
    return true;
}

void TelemetryStore::write(Kind kind, uint16_t session, uint32_t tsMs,
                           std::string_view payload, long long wallMs)
{
    if (payload.empty()) {
        return;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    if (!ensureFileLocked(kind, wallMs)) {
        return;
    }

    RecordHeader header{};
    header.wallMs = static_cast<uint64_t>(wallMs);
    header.session = session;
    header.tsMs = tsMs;
    header.len = static_cast<uint16_t>(payload.size());

    std::ofstream &stream = (kind == Kind::Thermal) ? thermal_ : env_;
    stream.write(reinterpret_cast<const char *>(&header), sizeof(header));
    stream.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    stream.flush();

    if (!stream.good()) {
        if (!errorLogged_) {
            LOG_WARN << "telemetry store: 写入失败（" << nameFor(kind) << "）";
            errorLogged_ = true;
        }
        return;
    }

    bytesWritten_ += static_cast<long long>(sizeof(header) + payload.size());
    lastWriteMs_ = wallMs;
    if (kind == Kind::Thermal) {
        ++thermalRecords_;
    } else {
        ++envRecords_;
    }
}

void TelemetryStore::writeThermal(uint16_t session, uint32_t tsMs,
                                  std::string_view payload, long long wallMs)
{
    write(Kind::Thermal, session, tsMs, payload, wallMs);
}

void TelemetryStore::writeEnv(uint16_t session, uint32_t tsMs, std::string_view payload,
                              long long wallMs)
{
    write(Kind::Env, session, tsMs, payload, wallMs);
}

void TelemetryStore::purgeOlderThanHours(int hours)
{
    if (hours <= 0) {
        return;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    const auto cutoff =
        std::filesystem::file_time_type::clock::now() - std::chrono::hours(hours);
    std::error_code ec;
    int removed = 0;

    for (const auto kind : {Kind::Thermal, Kind::Env}) {
        const auto dir = dirFor(kind);
        if (!std::filesystem::exists(dir, ec)) {
            continue;
        }
        for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
            if (ec || !entry.is_regular_file()) {
                continue;
            }
            std::error_code rmEc;
            const auto mtime = std::filesystem::last_write_time(entry.path(), rmEc);
            if (rmEc) {
                continue;
            }
            if (mtime < cutoff) {
                std::error_code delEc;
                if (std::filesystem::remove(entry.path(), delEc)) {
                    ++removed;
                }
            }
        }
    }

    if (removed > 0) {
        LOG_INFO << "telemetry store: 清理 " << removed << " 个过期归档文件";
    }
}

Json::Value TelemetryStore::status() const
{
    std::lock_guard<std::mutex> lock(mutex_);

    Json::Value json;
    json["dataDir"] = dataDir_.string();
    json["thermalRecords"] = static_cast<Json::Int64>(thermalRecords_);
    json["envRecords"] = static_cast<Json::Int64>(envRecords_);
    json["bytesWritten"] = static_cast<Json::Int64>(bytesWritten_);
    json["lastWriteAt"] = static_cast<Json::Int64>(lastWriteMs_);
    json["thermalFile"] = thermalFile_;
    json["envFile"] = envFile_;
    return json;
}

}  // namespace o431
