// 多设备实时注册表：实时层按设备隔离（各自 Camera/Thermal/Vision），录像列表、事件与设置仍共用。
#pragma once

#include <json/json.h>

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace o431 {

class CameraService;
class ThermalService;
class VisionService;
class RecordingRepository;
class EventRepository;

struct DeviceContext {
    std::string id;
    std::shared_ptr<CameraService> camera;
    std::shared_ptr<ThermalService> thermal;
    std::shared_ptr<VisionService> vision;
};

class DeviceRegistry {
  public:
    DeviceRegistry(std::shared_ptr<RecordingRepository> recordings,
                   std::filesystem::path recordingsDir,
                   int segmentSeconds,
                   bool autoRecord,
                   std::filesystem::path eventsDir,
                   std::shared_ptr<EventRepository> events,
                   std::string visionUrl,
                   bool visionEnabled);

    /* 未知设备首次出现时创建上下文；id 非法时归到 "default" */
    std::shared_ptr<DeviceContext> getOrCreate(const std::string &device);

    std::shared_ptr<DeviceContext> find(const std::string &device) const;

    std::string lastDeviceId() const;

    std::vector<std::string> ids() const;

    std::filesystem::path recordingPath(const std::string &file) const;
    std::filesystem::path recordingsDir() const
    {
        return recordingsDir_;
    }

    /* 给 /api/devices 用：每台设备的 camera/thermal/vision/mqtt 状态 */
    Json::Value statusJson() const;

    // 规范化设备 ID，非法时归到 "default"。
    static std::string normalize(const std::string &device);

  private:
    std::shared_ptr<RecordingRepository> recordings_;
    std::filesystem::path recordingsDir_;
    int segmentSeconds_;
    bool autoRecord_;
    std::filesystem::path eventsDir_;
    std::shared_ptr<EventRepository> events_;
    std::string visionUrl_;
    bool visionEnabled_;

    mutable std::mutex mutex_;
    std::map<std::string, std::shared_ptr<DeviceContext>> devices_;
    std::string lastDevice_;
};

inline std::shared_ptr<DeviceRegistry> &globalDeviceRegistry()
{
    static std::shared_ptr<DeviceRegistry> instance;
    return instance;
}

}  // namespace o431
