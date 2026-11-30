#include <drogon/drogon.h>
#include <drogon/orm/DbConfig.h>

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>

#include "CameraService.h"
#include "MqttSubscriber.h"
#include "RecordingRepository.h"
#include "TaskRepository.h"
#include "ThermalService.h"
#include "VisionService.h"

int main()
{
    // SQLite 数据库文件，可用环境变量 O431_DB 覆盖
    const char *dbEnv = std::getenv("O431_DB");
    const std::string dbPath = (dbEnv != nullptr) ? dbEnv : "./tasks.db";

    // 录像文件目录，可用环境变量 O431_RECORDINGS_DIR 覆盖
    const char *recEnv = std::getenv("O431_RECORDINGS_DIR");
    const std::filesystem::path recordingsDir =
        (recEnv != nullptr) ? recEnv : "./recordings";
    std::error_code ec;
    std::filesystem::create_directories(recordingsDir, ec);

    drogon::orm::Sqlite3Config dbConfig;
    dbConfig.connectionNumber = 1;
    dbConfig.filename = dbPath;
    dbConfig.name = "default";
    dbConfig.timeout = -1.0;
    drogon::app().addDbClient(dbConfig);

    // 启动时建表 + 创建摄像头运行时
    drogon::app().registerBeginningAdvice([dbPath, recordingsDir]() {
        auto db = drogon::app().getDbClient("default");

        o431::TaskRepository taskRepo(db);
        taskRepo.ensureSchema();

        auto recordingRepo = std::make_shared<o431::RecordingRepository>(db);
        recordingRepo->ensureSchema();

        o431::globalCameraService() =
            std::make_shared<o431::CameraService>(recordingRepo, recordingsDir);

        /* 热成像 + 环境数据的运行时状态（见 ThermalService） */
        o431::globalThermalService() = std::make_shared<o431::ThermalService>();

        /*
         * MQTT 遥测通道（可选）：订阅 broker 上的热成像/环境帧，解析后喂给
         * ThermalService / CameraService，并经 LiveHub 转发给浏览器。
         * broker 不在线只打日志，HTTP/WebSocket 服务不受影响（设备仍可走 WS 上传）。
         */
        o431::globalMqttSubscriber() = std::make_shared<o431::MqttSubscriber>();
        if (!o431::globalMqttSubscriber()->start()) {
            LOG_WARN << "MQTT 遥测通道未启动（设备可继续用 WebSocket 上传）";
        }

        /*
         * YOLO 检测桥（可选）：相机帧按 5fps 抽帧 POST 给独立检测服务
         * （yolo/detector_service.py）。开关默认关闭，前端设置页/监控页可切。
         */
        const char *visionUrlEnv = std::getenv("O431_VISION_URL");
        const char *visionEnabledEnv = std::getenv("O431_VISION_ENABLED");
        const std::string visionUrl =
            (visionUrlEnv != nullptr && *visionUrlEnv != '\0') ? visionUrlEnv
                                                               : "http://127.0.0.1:8765";
        const bool visionEnabled = visionEnabledEnv != nullptr && std::atoi(visionEnabledEnv) != 0;
        o431::globalVisionService() =
            std::make_shared<o431::VisionService>(visionUrl, visionEnabled);

        LOG_INFO << "O431_backend ready | SQLite = " << dbPath
                 << " | recordings = " << recordingsDir.string();
    });

    // HTTP 监听地址和端口（可用 O431_PORT 覆盖，默认 5555）
    const char *portEnv = std::getenv("O431_PORT");
    const unsigned short port =
        (portEnv != nullptr) ? static_cast<unsigned short>(std::stoi(portEnv)) : 5555;
    drogon::app().addListener("0.0.0.0", port);

    // 统一给普通响应加 CORS 响应头，方便前端跨域直连
    drogon::app().registerPreSendingAdvice(
        [](const drogon::HttpRequestPtr &req, const drogon::HttpResponsePtr &resp) {
            resp->addCorsHeaders(req);
        });

    drogon::app().run();
    return 0;
}
