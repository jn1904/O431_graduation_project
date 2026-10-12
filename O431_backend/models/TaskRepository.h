#pragma once

#include <drogon/orm/DbClient.h>

#include <optional>
#include <string>
#include <vector>

#include "Task.h"

namespace o431 {

/** 任务的 SQLite 数据访问层（用 Drogon ORM 的参数化 SQL）。 */
class TaskRepository {
  public:
    explicit TaskRepository(drogon::orm::DbClientPtr db);

    /** 建表（IF NOT EXISTS），启动时调用一次。 */
    void ensureSchema();

    std::vector<Task> list(const std::optional<bool> &done);
    std::optional<Task> findById(long long id);

    std::optional<Task> create(const std::string &title, const std::string &description);
    std::optional<Task> replace(long long id,
                                const std::string &title,
                                const std::string &description,
                                bool done);
    bool remove(long long id);

  private:
    Task fromRow(const drogon::orm::Row &row) const;

    drogon::orm::DbClientPtr db_;
};

}  // namespace o431
