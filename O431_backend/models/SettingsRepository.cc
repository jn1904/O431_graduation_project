#include "SettingsRepository.h"

#include <drogon/drogon.h>

#include <sstream>
#include <string>
#include <utility>

namespace o431 {

Json::Value defaultSettings()
{
    Json::Value s;
    s["bodyTempLowC"] = 36.0;
    s["bodyTempHighC"] = 37.2;
    s["brightness"] = 95;
    s["theme"] = "light";
    s["gasWarnPpm"] = 50;
    s["gasAlarmPpm"] = 200;
    // 当前载板 MQ-5 模块 DO 接 PA1，默认按 DO 低电平报警；AO 接法可在前端切回。
    s["gasInputMode"] = "do";
    s["gasDoActiveLow"] = true;
    return s;
}

Json::Value makeApplyCommand(const Json::Value &settings)
{
    Json::Value cmd;
    cmd["cmd"] = "apply_settings";

    for (const char *key : {"bodyTempLowC", "bodyTempHighC", "brightness", "theme",
                            "gasInputMode", "gasDoActiveLow"}) {
        if (settings.isMember(key)) {
            cmd[key] = settings[key];
        }
    }
    return cmd;
}

SettingsRepository::SettingsRepository(drogon::orm::DbClientPtr db) : db_(std::move(db))
{
}

void SettingsRepository::ensureSchema()
{
    db_->execSqlSync(
        "CREATE TABLE IF NOT EXISTS settings ("
        "  id INTEGER PRIMARY KEY CHECK (id = 1),"
        "  json TEXT NOT NULL,"
        "  updated_at TEXT NOT NULL DEFAULT (datetime('now','localtime'))"
        ")");
}

Json::Value SettingsRepository::load()
{
    Json::Value defaults = defaultSettings();

    try {
        auto result = db_->execSqlSync("SELECT json FROM settings WHERE id = 1");
        if (result.size() == 0) {
            return defaults;
        }

        const std::string text = result[0]["json"].as<std::string>();
        Json::Value parsed;
        Json::CharReaderBuilder builder;
        std::string errs;
        std::istringstream stream(text);
        if (!Json::parseFromStream(builder, stream, &parsed, &errs) ||
            !parsed.isObject()) {
            LOG_WARN << "settings: 存储的 JSON 无法解析，使用默认值";
            return defaults;
        }

        /* 补齐缺失项，方便以后新增设置项 */
        for (const auto &key : defaults.getMemberNames()) {
            if (!parsed.isMember(key)) {
                parsed[key] = defaults[key];
            }
        }
        return parsed;
    } catch (const std::exception &e) {
        LOG_WARN << "settings: 读取失败: " << e.what();
        return defaults;
    }
}

bool SettingsRepository::save(const Json::Value &settings)
{
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    const std::string text = Json::writeString(writer, settings);

    try {
        db_->execSqlSync(
            "INSERT INTO settings(id, json) VALUES(1, ?)"
            " ON CONFLICT(id) DO UPDATE SET json = excluded.json,"
            " updated_at = datetime('now','localtime')",
            text);
        return true;
    } catch (const std::exception &e) {
        LOG_ERROR << "settings: 保存失败: " << e.what();
        return false;
    }
}

}  // namespace o431
