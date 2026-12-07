#pragma once

#include <drogon/HttpController.h>

#include <string>

namespace o431 {

// 设备设置/手动报警接口（GET/PUT /api/settings、POST /api/device/alarm）
class SettingsController : public drogon::HttpController<SettingsController> {
  public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(SettingsController::getSettings, "/api/settings", drogon::Get);
    ADD_METHOD_TO(SettingsController::updateSettings, "/api/settings", drogon::Put);
    ADD_METHOD_TO(SettingsController::manualAlarm, "/api/device/alarm", drogon::Post);
    METHOD_LIST_END

    void getSettings(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void updateSettings(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void manualAlarm(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);

  private:
    static void sendError(std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                          drogon::HttpStatusCode code,
                          const std::string &message);
};

}  // namespace o431
