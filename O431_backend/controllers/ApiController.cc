#include "ApiController.h"

#include <chrono>
#include <string>

using namespace drogon;

namespace o431 {

namespace {

long long nowMillis()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

}  // namespace

// GET /api/hello：返回服务问候与时间戳
void ApiController::hello(const HttpRequestPtr &req,
                          std::function<void(const HttpResponsePtr &)> &&callback)
{
    (void)req;

    Json::Value body;
    body["message"] = "Hello from O431_backend!";
    body["service"] = "O431_backend";
    body["time"] = static_cast<Json::Int64>(nowMillis());

    callback(HttpResponse::newHttpJsonResponse(body));
}

// GET /api/echo：回显 name 查询参数
void ApiController::echo(const HttpRequestPtr &req,
                         std::function<void(const HttpResponsePtr &)> &&callback)
{
    std::string name = req->getParameter("name");
    if (name.empty()) {
        name = "world";
    }

    Json::Value body;
    body["message"] = "Hello, " + name + "!";
    body["time"] = static_cast<Json::Int64>(nowMillis());

    callback(HttpResponse::newHttpJsonResponse(body));
}

// GET /api/health：健康检查
void ApiController::health(const HttpRequestPtr &req,
                           std::function<void(const HttpResponsePtr &)> &&callback)
{
    (void)req;

    Json::Value body;
    body["status"] = "ok";
    body["time"] = static_cast<Json::Int64>(nowMillis());

    callback(HttpResponse::newHttpJsonResponse(body));
}

}  // namespace o431
