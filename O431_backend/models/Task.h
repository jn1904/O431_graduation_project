#pragma once

#include <json/json.h>
#include <string>

namespace o431 {

/** 一条任务记录。 */
struct Task {
    long long id = 0;
    std::string title;
    std::string description;
    bool done = false;
    std::string createdAt;
    std::string updatedAt;

    Json::Value toJson() const;
};

}  // namespace o431
