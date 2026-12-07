#pragma once

#include <drogon/orm/DbClient.h>
#include <json/json.h>

#include <memory>

namespace o431 {

/** 默认设置（首次启动 / 数据库里没有记录时使用）。 */
Json::Value defaultSettings();

/** 把设置对象转成 ESP32 能识别的 apply_settings 指令 JSON。 */
Json::Value makeApplyCommand(const Json::Value &settings);

// 全局设置（单设备部署）：SQLite settings 表只有一行（id=1），存一个 JSON 文本。
class SettingsRepository {
  public:
    explicit SettingsRepository(drogon::orm::DbClientPtr db);

    void ensureSchema();

    Json::Value load();
    bool save(const Json::Value &settings);

  private:
    drogon::orm::DbClientPtr db_;
};

inline std::shared_ptr<SettingsRepository> &globalSettingsRepository()
{
    static std::shared_ptr<SettingsRepository> instance;
    return instance;
}

}  // namespace o431
