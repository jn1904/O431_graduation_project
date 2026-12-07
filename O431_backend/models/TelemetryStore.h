#pragma once

#include <json/json.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string_view>

namespace o431 {

// 热成像 / 环境数据的本地归档：按小时滚动追加写，避免海量小文件。
class TelemetryStore {
  public:
    explicit TelemetryStore(std::filesystem::path dataDir);

    void writeThermal(uint16_t session, uint32_t tsMs, std::string_view payload,
                      long long wallMs);
    void writeEnv(uint16_t session, uint32_t tsMs, std::string_view payload,
                  long long wallMs);

    // 删除超过 age 的归档文件；当前正在写的文件 mtime 很新，不会被误删。
    void purgeOlderThanHours(int hours);

    // 归档运行状态。
    Json::Value status() const;

  private:
    enum class Kind { Thermal, Env };

    void write(Kind kind, uint16_t session, uint32_t tsMs, std::string_view payload,
               long long wallMs);
    bool ensureFileLocked(Kind kind, long long wallMs);
    std::filesystem::path dirFor(Kind kind) const;
    const char *nameFor(Kind kind) const;

    mutable std::mutex mutex_;
    std::filesystem::path dataDir_;

    std::ofstream thermal_;
    std::ofstream env_;
    int thermalHour_ = -1;
    int envHour_ = -1;
    std::string thermalFile_;
    std::string envFile_;

    long long thermalRecords_ = 0;
    long long envRecords_ = 0;
    long long bytesWritten_ = 0;
    long long lastWriteMs_ = 0;
    bool errorLogged_ = false;
};

inline std::shared_ptr<TelemetryStore> &globalTelemetryStore()
{
    static std::shared_ptr<TelemetryStore> instance;
    return instance;
}

}  // namespace o431
