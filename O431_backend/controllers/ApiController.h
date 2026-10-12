#pragma once

#include <drogon/HttpController.h>

namespace o431 {

/**
 * @brief 最简单的示例 API 控制器。
 *
 *   GET /api/hello   -> {"message": "...", "service": "...", "time": ...}
 *   GET /api/echo    -> {"message": "Hello, <name>!"}   (查询参数 name)
 *   GET /api/health  -> {"status": "ok", "time": ...}
 */
class ApiController : public drogon::HttpController<ApiController> {
  public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(ApiController::hello, "/api/hello", drogon::Get);
    ADD_METHOD_TO(ApiController::echo, "/api/echo", drogon::Get);
    ADD_METHOD_TO(ApiController::health, "/api/health", drogon::Get);
    METHOD_LIST_END

    void hello(const drogon::HttpRequestPtr &req,
               std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void echo(const drogon::HttpRequestPtr &req,
              std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void health(const drogon::HttpRequestPtr &req,
                std::function<void(const drogon::HttpResponsePtr &)> &&callback);
};

}  // namespace o431
