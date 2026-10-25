#pragma once

#include <drogon/HttpController.h>

#include <functional>

namespace o431 {

/**
 * @brief 热成像 / 遥测的 HTTP 接口。
 *
 *   GET /api/thermal/latest    最新热成像帧（统一帧格式的二进制，首次加载用）
 *   GET /api/thermal/status    遥测状态（在线、fps、时间戳、环境数据）
 *   GET /api/telemetry/status  同上（历史路径，保留兼容）
 *
 * 实时流走 WebSocket：/api/telemetry/live（见 ThermalWsController）。
 */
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
