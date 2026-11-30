#include "VisionService.h"

#include <drogon/HttpClient.h>

#include <chrono>
#include <memory>
#include <sstream>
#include <string_view>

#include "LiveHub.h"

namespace o431 {

namespace {

/* 抽帧上限：200ms 一帧 -> 5 fps（检测服务 ~31ms/帧，留余量） */
constexpr auto kSubmitInterval = std::chrono::milliseconds(200);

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

std::string describe(const drogon::HttpResponsePtr &resp)
{
    if (!resp) {
        return "no response";
    }
    std::ostringstream os;
    os << "HTTP " << static_cast<int>(resp->statusCode());
    return os.str();
}

}  // namespace

VisionService::VisionService(std::string url, bool enabled)
    : url_(std::move(url)), enabled_(enabled)
{
    LOG_INFO << "Vision: detector service " << url_
             << (enabled ? " (enabled)" : " (disabled)");
}

void VisionService::setEnabled(bool on)
{
    enabled_.store(on);
    LOG_INFO << "Vision: detection " << (on ? "enabled" : "disabled");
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

    std::weak_ptr<VisionService> weak = weak_from_this();
    client_->sendRequest(
        req,
        [weak](drogon::ReqResult result, const drogon::HttpResponsePtr &resp) {
            if (auto self = weak.lock()) {
                self->onResponse(result, resp);
            }
        },
        5.0);
}

void VisionService::onResponse(drogon::ReqResult result, const drogon::HttpResponsePtr &resp)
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

    Json::Value out;
    out["type"] = "detections";
    out["alarm"] = alarm;
    out["ms"] = ms;
    out["detections"] = root["detections"];

    {
        std::lock_guard<std::mutex> lock(mutex_);
        ++requests_;
        lastMs_ = ms;
        lastAlarm_ = alarm;
        lastDetections_ = root["detections"];
        lastOk_ = std::chrono::steady_clock::now();
        lastError_.clear();
    }

    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    LiveHub::vision().broadcastText(Json::writeString(writer, out));
}

Json::Value VisionService::statusJson() const
{
    Json::Value json;

    json["enabled"] = enabled_.load();
    json["url"] = url_;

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

    json["inFlight"] = inFlight_.load();
    return json;
}

std::shared_ptr<VisionService> &globalVisionService()
{
    static std::shared_ptr<VisionService> service;
    return service;
}

}  // namespace o431
