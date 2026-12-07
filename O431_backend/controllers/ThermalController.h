#pragma once

#include <drogon/HttpController.h>

#include <functional>

namespace o431 {

// 热成像/遥测 HTTP 接口（latest/status，实时流走 /api/telemetry/live 的 WS）
class ThermalController : public drogon::HttpController<ThermalController> {
  public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(ThermalController::latest, "/api/thermal/latest", drogon::Get);
    ADD_METHOD_TO(ThermalController::status, "/api/thermal/status", drogon::Get);
    ADD_METHOD_TO(ThermalController::status, "/api/telemetry/status", drogon::Get);
    METHOD_LIST_END

    void latest(const drogon::HttpRequestPtr &req,
                std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void status(const drogon::HttpRequestPtr &req,
                std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace o431
