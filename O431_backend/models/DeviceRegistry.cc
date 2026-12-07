#include "DeviceRegistry.h"

#include <drogon/drogon.h>

#include <cctype>
#include <utility>

#include "CameraService.h"
#include "EventRepository.h"
#include "MqttSubscriber.h"
#include "ThermalService.h"
#include "VisionService.h"

namespace o431 {

DeviceRegistry::DeviceRegistry(std::shared_ptr<RecordingRepository> recordings,
                               std::filesystem::path recordingsDir,
                               int segmentSeconds,
                               bool autoRecord,
                               std::filesystem::path eventsDir,
                               std::shared_ptr<EventRepository> events,
                               std::string visionUrl,
                               bool visionEnabled)
    : recordings_(std::move(recordings)),
      recordingsDir_(std::move(recordingsDir)),
      segmentSeconds_(segmentSeconds),
      autoRecord_(autoRecord),
      eventsDir_(std::move(eventsDir)),
      events_(std::move(events)),
      visionUrl_(std::move(visionUrl)),
      visionEnabled_(visionEnabled)
{
    std::error_code ec;
    std::filesystem::create_directories(recordingsDir_, ec);
}

std::string DeviceRegistry::normalize(const std::string &device)
{
    if (device.empty()) {
        return "default";
    }
    if (device.size() > 32) {
        return "default";
    }

    for (char c : device) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') {
            return "default";
        }
    }
    return device;
}

std::shared_ptr<DeviceContext> DeviceRegistry::getOrCreate(const std::string &device)
{
    const std::string id = normalize(device);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = devices_.find(id);
        if (it != devices_.end()) {
            lastDevice_ = id;
            return it->second;
        }
    }

    auto ctx = std::make_shared<DeviceContext>();
    ctx->id = id;
    ctx->camera = std::make_shared<CameraService>(
        recordings_, recordingsDir_, segmentSeconds_, id);
    ctx->thermal = std::make_shared<ThermalService>(id);
    ctx->vision = std::make_shared<VisionService>(
        visionUrl_, visionEnabled_, eventsDir_, events_, id);

    if (autoRecord_ && !ctx->camera->startRecording("")) {
        LOG_WARN << "device " << id << ": 自动录像启动失败";
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = devices_.find(id);
        if (it != devices_.end()) {
            lastDevice_ = id;
            return it->second;
        }
        devices_.emplace(id, ctx);
        lastDevice_ = id;
    }

    LOG_INFO << "device: 新设备 " << id << "（自动录像 "
             << (autoRecord_ ? "开" : "关") << "）";
    return ctx;
}

std::shared_ptr<DeviceContext> DeviceRegistry::find(const std::string &device) const
{
    const std::string id = normalize(device);

    std::lock_guard<std::mutex> lock(mutex_);
    auto it = devices_.find(id);
    return it != devices_.end() ? it->second : nullptr;
}

std::string DeviceRegistry::lastDeviceId() const
{
    std::lock_guard<std::mutex> lock(mutex_);

    if (!lastDevice_.empty()) {
        return lastDevice_;
    }
    if (!devices_.empty()) {
        return devices_.begin()->first;
    }
    return {};
}

std::vector<std::string> DeviceRegistry::ids() const
{
    std::vector<std::string> out;

    std::lock_guard<std::mutex> lock(mutex_);
    out.reserve(devices_.size());
    for (const auto &kv : devices_) {
        out.push_back(kv.first);
    }
    return out;
}

std::filesystem::path DeviceRegistry::recordingPath(const std::string &file) const
{
    return recordingsDir_ / file;
}

Json::Value DeviceRegistry::statusJson() const
{
    std::vector<std::shared_ptr<DeviceContext>> contexts;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        contexts.reserve(devices_.size());
        for (const auto &kv : devices_) {
            contexts.push_back(kv.second);
        }
    }

    auto mqtt = globalMqttSubscriber();
    Json::Value array(Json::arrayValue);

    for (const auto &ctx : contexts) {
        Json::Value item;

        item["id"] = ctx->id;

        Json::Value camera =
            ctx->camera ? ctx->camera->status() : Json::Value(Json::objectValue);
        Json::Value thermal =
            ctx->thermal ? ctx->thermal->status() : Json::Value(Json::objectValue);

        item["camera"] = camera;
        item["thermal"] = thermal;
        if (ctx->vision) {
            item["vision"] = ctx->vision->statusJson();
        }

        const bool camera_online = camera.get("online", false).asBool();
        const bool thermal_online = thermal.get("online", false).asBool();
        const bool env_online = thermal.get("envOnline", false).asBool();

        /* 环境帧也算在线：S3 纯网关没有摄像头/热成像时前端仍能选到它 */
        item["online"] = camera_online || thermal_online || env_online;

        if (mqtt) {
            item["mqtt"] = mqtt->statusForDevice(ctx->id);
        }

        array.append(item);
    }

    return array;
}

}  // namespace o431
