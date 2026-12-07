#pragma once

#include <drogon/HttpController.h>

#include <optional>
#include <string>

namespace o431 {

// 存储/留存/报警事件接口：留存状态与事件列表、快照、删除
class StorageController : public drogon::HttpController<StorageController> {
  public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(StorageController::storageStatus, "/api/storage/status", drogon::Get);
    ADD_METHOD_TO(StorageController::listEvents, "/api/events", drogon::Get);
    ADD_METHOD_TO(StorageController::getEvent, "/api/events/{id}", drogon::Get);
    ADD_METHOD_TO(StorageController::getSnapshot, "/api/events/{id}/snapshot", drogon::Get);
    ADD_METHOD_TO(StorageController::getThermal, "/api/events/{id}/thermal", drogon::Get);
    ADD_METHOD_TO(StorageController::deleteEvent, "/api/events/{id}", drogon::Delete);
    METHOD_LIST_END

    void storageStatus(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void listEvents(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void getEvent(const drogon::HttpRequestPtr &req,
                  std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void getSnapshot(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void getThermal(const drogon::HttpRequestPtr &req,
                    std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void deleteEvent(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);

  private:
    static void sendError(std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                          drogon::HttpStatusCode code,
                          const std::string &message);
    static std::optional<long long> parseEventId(const std::string &path);
};

}  // namespace o431
