#include "Recording.h"

namespace o431 {

Json::Value Recording::toJson() const
{
    Json::Value json;
    json["id"] = static_cast<Json::Int64>(id);
    json["name"] = name;
    json["file"] = file;
    json["frameCount"] = static_cast<Json::Int64>(frameCount);
    json["fps"] = fps;
    json["sizeBytes"] = static_cast<Json::Int64>(sizeBytes);
    json["durationMs"] = static_cast<Json::Int64>(durationMs);
    json["createdAt"] = createdAt;
    json["startedAtMs"] = static_cast<Json::Int64>(startedAtMs);
    json["endedAtMs"] = static_cast<Json::Int64>(endedAtMs);
    json["kind"] = kind;
    json["pinned"] = pinned;
    json["eventId"] = static_cast<Json::Int64>(eventId);
    const bool isMp4 = file.size() > 4 && file.compare(file.size() - 4, 4, ".mp4") == 0;
    json["format"] = isMp4 ? "mp4" : "mjpeg";
    json["url"] = "/api/recordings/" + std::to_string(id) + "/video";
    return json;
}

}  // namespace o431
