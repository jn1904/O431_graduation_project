#pragma once

#include <drogon/HttpController.h>

namespace o431 {

/* YOLO 检测开关与状态 */
class VisionController : public drogon::HttpController<VisionController> {
  public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(VisionController::status, "/api/vision/status", drogon::Get);
    ADD_METHOD_TO(VisionController::enable, "/api/vision/enable", drogon::Post);
    METHOD_LIST_END

    void status(const drogon::HttpRequestPtr &req,
                std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    /* body: {"enabled": true|false} */
    void enable(const drogon::HttpRequestPtr &req,
                std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace o431
