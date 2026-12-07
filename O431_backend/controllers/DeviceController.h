// 设备控制接口：指令走 MQTT 下发（cmd/status/devices）
#pragma once

#include <drogon/HttpController.h>

#include <functional>

namespace o431 {

class DeviceController : public drogon::HttpController<DeviceController> {
  public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(DeviceController::cmd, "/api/device/cmd", drogon::Post);
    ADD_METHOD_TO(DeviceController::status, "/api/device/status", drogon::Get);
    ADD_METHOD_TO(DeviceController::devices, "/api/devices", drogon::Get);
    METHOD_LIST_END

    void cmd(const drogon::HttpRequestPtr &req,
             std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void status(const drogon::HttpRequestPtr &req,
                std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void devices(const drogon::HttpRequestPtr &req,
                 std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace o431
