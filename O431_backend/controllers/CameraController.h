#pragma once

#include <drogon/HttpController.h>

#include <optional>
#include <string>

namespace o431 {

/**
 * @brief 摄像头 / 录像接口。
 *
 *   POST   /api/camera/frame              ESP32 上传一帧 JPEG（需 X-Auth-Token）
 *   GET    /api/camera/latest             最新一帧 JPEG
 *   GET    /api/camera/status             在线状态 / fps / 录制状态
 *   POST   /api/recordings/start          开始录制  body 可选 {"name":"..."}
 *   POST   /api/recordings/stop           停止录制
 *   GET    /api/recordings                录像列表
 *   GET    /api/recordings/{id}           单个录像信息
 *   GET    /api/recordings/{id}/video     录像文件（.mjpeg，支持 Range）
 *   DELETE /api/recordings/{id}           删除录像
 */
class CameraController : public drogon::HttpController<CameraController> {
  public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(CameraController::uploadFrame, "/api/camera/frame", drogon::Post);
    ADD_METHOD_TO(CameraController::latestFrame, "/api/camera/latest", drogon::Get);
    ADD_METHOD_TO(CameraController::status, "/api/camera/status", drogon::Get);

    ADD_METHOD_TO(CameraController::startRecording, "/api/recordings/start", drogon::Post);
    ADD_METHOD_TO(CameraController::stopRecording, "/api/recordings/stop", drogon::Post);
    ADD_METHOD_TO(CameraController::listRecordings, "/api/recordings", drogon::Get);
    ADD_METHOD_TO(CameraController::getRecording, "/api/recordings/{id}", drogon::Get);
    ADD_METHOD_TO(CameraController::deleteRecording, "/api/recordings/{id}", drogon::Delete);
    ADD_METHOD_TO(CameraController::video, "/api/recordings/{id}/video", drogon::Get);
    METHOD_LIST_END

    void uploadFrame(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void latestFrame(const drogon::HttpRequestPtr &req,
                     std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void status(const drogon::HttpRequestPtr &req,
                std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void startRecording(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void stopRecording(const drogon::HttpRequestPtr &req,
                       std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void listRecordings(const drogon::HttpRequestPtr &req,
                        std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void getRecording(const drogon::HttpRequestPtr &req,
                      std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void deleteRecording(const drogon::HttpRequestPtr &req,
                         std::function<void(const drogon::HttpResponsePtr &)> &&callback);

    void video(const drogon::HttpRequestPtr &req,
               std::function<void(const drogon::HttpResponsePtr &)> &&callback);

  private:
    static void sendError(std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                          drogon::HttpStatusCode code,
                          const std::string &message);
    static std::optional<long long> parseRecordingId(const std::string &path);
    static std::string cameraToken();
};

}  // namespace o431
