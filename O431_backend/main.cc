#include <drogon/drogon.h>
#include <drogon/orm/DbConfig.h>

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>

#include "AlarmService.h"
#include "CameraService.h"
#include "DeviceRegistry.h"
#include "EventRepository.h"
#include "MqttSubscriber.h"
#include "RecordingRepository.h"
#include "RetentionService.h"
#include "SettingsRepository.h"
#include "StorageConfig.h"
#include "TaskRepository.h"
#include "TelemetryStore.h"
#include "ThermalService.h"
#include "VisionService.h"

// 后端入口：装配存储、服务与 MQTT 后启动 Drogon
int main()
{
    // SQLite 数据库文件，可用环境变量 O431_DB 覆盖
    const char *dbEnv = std::getenv("O431_DB");
    const std::string dbPath = (dbEnv != nullptr) ? dbEnv : "./tasks.db";

    // 存储/留存策略见 models/StorageConfig.h，录像按 10 分钟分段后台转 H.264
    const o431::StorageConfig storage = o431::storageConfigFromEnv();
    std::error_code ec;
    std::filesystem::create_directories(storage.recordingsDir, ec);
    std::filesystem::create_directories(storage.eventsDir(), ec);
    std::filesystem::create_directories(storage.thermalDir(), ec);
    std::filesystem::create_directories(storage.envDir(), ec);

    drogon::orm::Sqlite3Config dbConfig;
    dbConfig.connectionNumber = 1;
    dbConfig.filename = dbPath;
    dbConfig.name = "default";
    dbConfig.timeout = -1.0;
    drogon::app().addDbClient(dbConfig);

    // 启动时建表 + 创建摄像头运行时
    drogon::app().registerBeginningAdvice([dbPath, storage]() {
        auto db = drogon::app().getDbClient("default");

        o431::TaskRepository taskRepo(db);
        taskRepo.ensureSchema();

        auto recordingRepo = std::make_shared<o431::RecordingRepository>(db);
        recordingRepo->ensureSchema();

        auto eventRepo = std::make_shared<o431::EventRepository>(db);
        eventRepo->ensureSchema();

        const int staleEvents = eventRepo->closeOpenEvents();
        if (staleEvents > 0) {
            LOG_WARN << "alarm_events: 收尾 " << staleEvents
                     << " 条上次进程遗留的未结束事件";
        }

        // 全局设置（体温阈值/亮度/主题等），设备上线时自动补发
        auto settingsRepo = std::make_shared<o431::SettingsRepository>(db);
        settingsRepo->ensureSchema();
        o431::globalSettingsRepository() = settingsRepo;

        // 热成像/环境数据归档（7 天留存）
        o431::globalTelemetryStore() =
            std::make_shared<o431::TelemetryStore>(storage.dataDir);

        // YOLO 检测桥配置：每设备独立 VisionService，检测服务为独立 Python 进程
        const char *visionUrlEnv = std::getenv("O431_VISION_URL");
        const char *visionEnabledEnv = std::getenv("O431_VISION_ENABLED");
        const std::string visionUrl =
            (visionUrlEnv != nullptr && *visionUrlEnv != '\0') ? visionUrlEnv
                                                               : "http://127.0.0.1:8765";
        const bool visionEnabled = visionEnabledEnv != nullptr && std::atoi(visionEnabledEnv) != 0;

        // 多设备实时注册表：设备首次通过相机 WS/MQTT 出现时自动创建各 Service 并录像
        o431::globalDeviceRegistry() = std::make_shared<o431::DeviceRegistry>(
            recordingRepo, storage.recordingsDir, storage.segmentSeconds,
            storage.autoRecord, storage.eventsDir(), eventRepo, visionUrl, visionEnabled);

        // 气体报警：从环境帧 buzzer 位检测，保护前后 pre/post 秒录像分段（pinned）
        o431::globalAlarmService() = std::make_shared<o431::AlarmService>(
            eventRepo, storage.eventsDir(), storage.alarmPreSec, storage.alarmPostSec);

        // 留存清理线程：启动即跑一轮，之后每 10 分钟一次
        o431::globalRetentionService() = std::make_shared<o431::RetentionService>(
            storage, recordingRepo, eventRepo);
        o431::globalRetentionService()->start();

        // MQTT 遥测通道（可选）：broker 不在线只打日志，HTTP/WS 服务不受影响
        o431::globalMqttSubscriber() = std::make_shared<o431::MqttSubscriber>();
        if (!o431::globalMqttSubscriber()->start()) {
            LOG_WARN << "MQTT 遥测通道未启动（设备可继续用 WebSocket 上传）";
        }

        LOG_INFO << "O431_backend ready | SQLite = " << dbPath
                 << " | recordings = " << storage.recordingsDir.string()
                 << " | data = " << storage.dataDir.string()
                 << " | video " << storage.videoRetentionHours << "h, telemetry "
                 << storage.telemetryRetentionDays << "d, alarm "
                 << (storage.alarmRetentionDays == 0
                         ? std::string("forever")
                         : std::to_string(storage.alarmRetentionDays) + "d");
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
