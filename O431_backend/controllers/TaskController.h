#pragma once

#include <drogon/HttpController.h>

#include <optional>
#include <string>

#include "TaskRepository.h"

namespace o431 {

// 任务 CRUD 接口（/api/tasks）
class TaskController : public drogon::HttpController<TaskController> {
  public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(TaskController::list, "/api/tasks", drogon::Get);
    ADD_METHOD_TO(TaskController::create, "/api/tasks", drogon::Post);
    ADD_METHOD_TO(TaskController::getOne, "/api/tasks/{id}", drogon::Get);
    ADD_METHOD_TO(TaskController::replace, "/api/tasks/{id}", drogon::Put);
    ADD_METHOD_TO(TaskController::remove, "/api/tasks/{id}", drogon::Delete);
    METHOD_LIST_END

    void list(const drogon::HttpRequestPtr &req,
              std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void create(const drogon::HttpRequestPtr &req,
                std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void getOne(const drogon::HttpRequestPtr &req,
                std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void replace(const drogon::HttpRequestPtr &req,
                 std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void remove(const drogon::HttpRequestPtr &req,
                std::function<void(const drogon::HttpResponsePtr &)> &&callback);

  private:
    TaskRepository repo() const;
    static std::optional<long long> parseId(const drogon::HttpRequestPtr &req);
    static void sendError(std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                          drogon::HttpStatusCode code,
                          const std::string &message);
};

}  // namespace o431
