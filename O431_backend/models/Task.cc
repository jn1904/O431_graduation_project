#include "Task.h"

namespace o431 {

Json::Value Task::toJson() const
{
    Json::Value json;
    json["id"] = static_cast<Json::Int64>(id);
    json["title"] = title;
    json["description"] = description;
    json["done"] = done;
    json["createdAt"] = createdAt;
    json["updatedAt"] = updatedAt;
    return json;
}

}  // namespace o431
