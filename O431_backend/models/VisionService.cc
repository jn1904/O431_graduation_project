#include "VisionService.h"

#include <drogon/HttpClient.h>

#include <chrono>
#include <cmath>
#include <fstream>
#include <memory>
#include <sstream>
#include <string_view>
#include <system_error>

#include "DeviceRegistry.h"
#include "EventRepository.h"
#include "LiveHub.h"
#include "ThermalService.h"

namespace o431 {

namespace {

/* 抽帧上限：200ms 一帧 -> 5 fps（检测服务 ~31ms/帧，留余量） */
constexpr auto kSubmitInterval = std::chrono::milliseconds(200);

/* 跌倒确认：连续 2 帧（~0.4s）确认；3 秒没有 fall 帧后结束 */
constexpr int kFallConfirmFrames = 2;
constexpr long long kFallHoldMs = 3000;

long long wallMillis()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

Json::Value parseJson(std::string_view text)
{
    Json::CharReaderBuilder builder;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    Json::Value root;
    std::string err;

    if (!reader->parse(text.data(), text.data() + text.size(), &root, &err)) {
        return Json::Value();
    }
    return root;
}

std::string toCompactJson(const Json::Value &value)
{
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    return Json::writeString(writer, value);
}

std::string describe(const drogon::HttpResponsePtr &resp)
{
    if (!resp) {
        return "no response";
    }
    std::ostringstream os;
    os << "HTTP " << static_cast<int>(resp->statusCode());
    return os.str();
}

bool writeFile(const std::filesystem::path &path, const char *data, std::size_t len)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }
    out.write(data, static_cast<std::streamsize>(len));
    out.flush();
    return out.good();
}

}  // namespace

VisionService::VisionService(std::string url,
                             bool enabled,
                             std::filesystem::path eventsDir,
                             std::shared_ptr<EventRepository> events,
                             std::string device)
    : url_(std::move(url)),
      device_(std::move(device)),
      enabled_(enabled),
      eventsDir_(std::move(eventsDir)),
      events_(std::move(events))
{
    std::error_code ec;
    std::filesystem::create_directories(eventsDir_, ec);

    LOG_INFO << "Vision: detector service " << url_
             << (enabled ? " (enabled)" : " (disabled)");
    watchdog_ = std::thread([this]() { watchdogLoop(); });
}

VisionService::~VisionService()
{
    stop_ = true;
    if (watchdog_.joinable()) {
        watchdog_.join();
    }
}

void VisionService::setEnabled(bool on)
{
    const bool was = enabled_.exchange(on);
    LOG_INFO << "Vision: detection " << (on ? "enabled" : "disabled");

    if (was && !on) {
        std::lock_guard<std::mutex> lock(fallMutex_);
        if (fallActive_) {
            endFallEvent(lastFallAtMs_ > 0 ? lastFallAtMs_ : wallMillis());
        }
        fallStreak_ = 0;
    }
}

void VisionService::submitFrame(const char *jpeg, std::size_t len)
{
    if (!enabled_.load() || jpeg == nullptr || len == 0) {
        return;
    }

    const auto now = std::chrono::steady_clock::now();

    if (inFlight_.load()) {
        return; /* 上一帧还没回来：直接丢这一帧，不排队 */
    }
    if (lastSubmit_.time_since_epoch().count() != 0 && now - lastSubmit_ < kSubmitInterval) {
        return;
    }

    /* 懒创建：本函数在 WS 的 IO 线程里调用，newHttpClient 用应用的事件循环 */
    if (!client_) {
        std::lock_guard<std::mutex> lock(clientMutex_);
        if (!client_) {
            client_ = drogon::HttpClient::newHttpClient(url_);
        }
        if (!client_) {
            std::lock_guard<std::mutex> stateLock(mutex_);
            ++errors_;
            lastError_ = "http client create failed";
            return;
        }
    }

    lastSubmit_ = now;
    inFlight_.store(true);

    auto req = drogon::HttpRequest::newHttpRequest();
    req->setMethod(drogon::Post);
    req->setPath("/infer");
    req->setContentTypeString("image/jpeg");
    req->setBody(std::string(jpeg, len));

    /* 触发帧留一份给跌倒事件快照（同一时刻只有一个在途请求） */
    auto frame = std::make_shared<std::string>(jpeg, len);
    std::weak_ptr<VisionService> weak = weak_from_this();
    client_->sendRequest(
        req,
        [weak, frame](drogon::ReqResult result, const drogon::HttpResponsePtr &resp) {
            if (auto self = weak.lock()) {
                self->onResponse(result, resp, *frame);
            }
        },
        5.0);
}

void VisionService::onResponse(drogon::ReqResult result,
                               const drogon::HttpResponsePtr &resp,
                               const std::string &frame)
{
    inFlight_.store(false);

    if (result != drogon::ReqResult::Ok || !resp || resp->statusCode() != drogon::k200OK) {
        std::lock_guard<std::mutex> lock(mutex_);
        ++errors_;
        lastError_ = (result != drogon::ReqResult::Ok) ? "request failed" : describe(resp);
        return;
    }

    Json::Value root = parseJson(resp->body());

    if (!root.isObject() || !root["detections"].isArray()) {
        std::lock_guard<std::mutex> lock(mutex_);
        ++errors_;
        lastError_ = "bad detector response";
        return;
    }

    const bool alarm = root.get("alarm", false).asBool();
    const double ms = root.get("ms", 0.0).asDouble();
    const Json::Value &detections = root["detections"];

    bool fallPresent = alarm;
    double maxConf = 0.0;

    for (const auto &det : detections) {
        if (det["label"].asString() != "fall") {
            continue;
        }
        fallPresent = true;
        const double conf = det.get("conf", 0.0).asDouble();
        if (conf > maxConf) {
            maxConf = conf;
        }
    }

    Json::Value out;
    out["type"] = "detections";
    out["alarm"] = alarm;
    out["ms"] = ms;
    out["detections"] = detections;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        ++requests_;
        lastMs_ = ms;
        lastAlarm_ = alarm;
        lastDetections_ = detections;
        lastOk_ = std::chrono::steady_clock::now();
        lastError_.clear();
    }

    LiveHub::vision(device_).broadcastText(toCompactJson(out));

    /* 关闭检测后，迟到的在途响应不再创建/延续跌倒事件 */
    if (enabled_.load()) {
        updateFallTracking(fallPresent, detections, maxConf, frame);
    }
}

void VisionService::updateFallTracking(bool fallPresent,
                                       const Json::Value &detections,
                                       double maxConf,
                                       const std::string &frame)
{
    const long long now = wallMillis();
    std::lock_guard<std::mutex> lock(fallMutex_);

    if (fallPresent) {
        lastFallAtMs_ = now;

        if (!fallActive_) {
            if (fallStreak_ == 0) {
                /* 新的一串 fall 帧：重置上一串的统计 */
                firstFallAtMs_ = now;
                fallFirstDetections_ = detections;
                fallMaxConf_ = 0.0;
            }
            if (maxConf > fallMaxConf_) {
                fallMaxConf_ = maxConf;
            }
            ++fallStreak_;

            if (fallStreak_ >= kFallConfirmFrames) {
                startFallEvent(firstFallAtMs_, frame);
            }
        } else {
            if (maxConf > fallMaxConf_) {
                fallMaxConf_ = maxConf;
            }
            ++fallFrames_;
        }
        return;
    }

    fallStreak_ = 0;
    if (!fallActive_) {
        fallMaxConf_ = 0.0;
        fallFirstDetections_ = Json::Value(Json::arrayValue);
    }

    if (fallActive_ && lastFallAtMs_ > 0 && now - lastFallAtMs_ >= kFallHoldMs) {
        endFallEvent(lastFallAtMs_);
    }
}

void VisionService::startFallEvent(long long startedAtMs, const std::string &frame)
{
    fallActive_ = true;
    fallStartedAtMs_ = startedAtMs;
    fallFrames_ = fallStreak_ > 0 ? fallStreak_ : 1;

    if (!events_) {
        return;
    }

    int tempCenti = 0;
    int humidityCenti = 0;
    int gasRaw = 0;
    int buzzer = 0;

    auto registry = globalDeviceRegistry();
    auto ctx = (registry != nullptr) ? registry->find(device_) : nullptr;

    if (ctx && ctx->thermal) {
        const Json::Value st = ctx->thermal->status();
        const Json::Value env = st["env"];

        if (env.isObject() && env.get("available", false).asBool()) {
            tempCenti =
                static_cast<int>(std::lround(env.get("temp", 0.0).asDouble() * 100.0));
            humidityCenti = static_cast<int>(
                std::lround(env.get("humidity", 0.0).asDouble() * 100.0));
            gasRaw = env.get("gasRaw", 0).asInt();
            buzzer = env.get("buzzer", 0).asInt();
        }
    }

    try {
        fallEventId_ = events_->create("fall", "alarm", startedAtMs, tempCenti,
                                       humidityCenti, gasRaw, buzzer);
    } catch (const std::exception &e) {
        LOG_WARN << "Vision: 创建跌倒事件失败: " << e.what();
        fallEventId_ = 0;
        return;
    }

    LOG_INFO << "Vision: 跌倒事件 #" << fallEventId_ << " 开始";

    Json::Value note;
    note["kind"] = "fall";
    note["frames"] = fallFrames_;
    note["maxConf"] = fallMaxConf_;
    note["detections"] = fallFirstDetections_;

    try {
        events_->setNote(fallEventId_, toCompactJson(note));
    } catch (const std::exception &e) {
        LOG_WARN << "Vision: 写入跌倒事件详情失败: " << e.what();
    }

    std::string snapshotFile;
    std::string thermalFile;

    if (!frame.empty()) {
        snapshotFile = "evt_" + std::to_string(fallEventId_) + ".jpg";
        if (!writeFile(eventsDir_ / snapshotFile, frame.data(), frame.size())) {
            snapshotFile.clear();
        }
    }

    if (ctx && ctx->thermal) {
        if (auto latest = ctx->thermal->latest()) {
            thermalFile = "evt_" + std::to_string(fallEventId_) + "_thermal.bin";
            if (!writeFile(eventsDir_ / thermalFile, latest->data(), latest->size())) {
                thermalFile.clear();
            }
        }
    }

    if (!snapshotFile.empty() || !thermalFile.empty()) {
        try {
            events_->setFiles(fallEventId_, thermalFile, snapshotFile);
        } catch (const std::exception &e) {
            LOG_WARN << "Vision: 保存跌倒快照信息失败: " << e.what();
        }
    }
}

void VisionService::endFallEvent(long long endedAtMs)
{
    if (!fallActive_) {
        return;
    }

    if (fallEventId_ != 0 && events_) {
        Json::Value note;
        note["kind"] = "fall";
        note["frames"] = fallFrames_;
        note["maxConf"] = fallMaxConf_;
        note["detections"] = fallFirstDetections_;

        try {
            events_->finish(fallEventId_, endedAtMs, "alarm");
            events_->setNote(fallEventId_, toCompactJson(note));
            LOG_INFO << "Vision: 跌倒事件 #" << fallEventId_ << " 结束（"
                     << fallFrames_ << " 帧）";
        } catch (const std::exception &e) {
            LOG_WARN << "Vision: 结束跌倒事件失败: " << e.what();
        }
    }

    fallActive_ = false;
    fallEventId_ = 0;
    fallStreak_ = 0;
    fallFrames_ = 0;
    fallStartedAtMs_ = 0;
    fallMaxConf_ = 0.0;
    fallFirstDetections_ = Json::Value(Json::arrayValue);
}

void VisionService::watchdogLoop()
{
    while (!stop_.load()) {
        std::this_thread::sleep_for(std::chrono::seconds(1));

        std::lock_guard<std::mutex> lock(fallMutex_);
        if (fallActive_ && lastFallAtMs_ > 0 &&
            wallMillis() - lastFallAtMs_ >= kFallHoldMs) {
            endFallEvent(lastFallAtMs_);
        }
    }
}

Json::Value VisionService::statusJson() const
{
    Json::Value json;

    json["enabled"] = enabled_.load();
    json["url"] = url_;
    json["device"] = device_;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        json["requests"] = static_cast<Json::UInt64>(requests_);
        json["errors"] = static_cast<Json::UInt64>(errors_);
        json["lastMs"] = lastMs_;
        json["alarm"] = lastAlarm_;
        json["detections"] = lastDetections_;
        json["lastError"] = lastError_;

        if (lastOk_.time_since_epoch().count() == 0) {
            json["lastResultAgeMs"] = -1;
        } else {
            const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - lastOk_)
                                 .count();
            json["lastResultAgeMs"] = static_cast<Json::Int64>(age);
        }
    }

    {
        std::lock_guard<std::mutex> lock(fallMutex_);
        json["fallActive"] = fallActive_;
        json["fallEventId"] = static_cast<Json::Int64>(fallEventId_);
        json["fallStartedAt"] = static_cast<Json::Int64>(fallStartedAtMs_);
        json["lastFallAt"] = static_cast<Json::Int64>(lastFallAtMs_);
    }

    json["inFlight"] = inFlight_.load();
    return json;
}

std::shared_ptr<VisionService> &globalVisionService()
{
    static std::shared_ptr<VisionService> service;
    return service;
}

}  // namespace o431
