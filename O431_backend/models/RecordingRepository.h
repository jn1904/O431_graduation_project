#pragma once

#include <drogon/orm/DbClient.h>

#include <optional>
#include <string>
#include <vector>

#include "Recording.h"

namespace o431 {

class RecordingRepository {
  public:
    explicit RecordingRepository(drogon::orm::DbClientPtr db);

    void ensureSchema();

    std::vector<Recording> list();
    std::optional<Recording> findById(long long id);

    Recording create(const std::string &name,
                     const std::string &file,
                     int fps,
                     long long frameCount,
                     long long sizeBytes,
                     long long durationMs);

    bool remove(long long id);

  private:
    Recording fromRow(const drogon::orm::Row &row) const;

    drogon::orm::DbClientPtr db_;
};

}  // namespace o431
