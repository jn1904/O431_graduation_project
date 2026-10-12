#include "TaskRepository.h"

#include <drogon/orm/Field.h>
#include <drogon/orm/Result.h>
#include <drogon/orm/Row.h>

#include <utility>

namespace o431 {

namespace {

constexpr const char *kColumns = "id, title, description, done, created_at, updated_at";

std::string selectSql()
{
    return std::string("SELECT ") + kColumns + " FROM tasks";
}

}  // namespace

TaskRepository::TaskRepository(drogon::orm::DbClientPtr db) : db_(std::move(db))
{
}

void TaskRepository::ensureSchema()
{
    db_->execSqlSync(
        "CREATE TABLE IF NOT EXISTS tasks ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  title TEXT NOT NULL,"
        "  description TEXT NOT NULL DEFAULT '',"
        "  done INTEGER NOT NULL DEFAULT 0,"
        "  created_at TEXT NOT NULL DEFAULT (datetime('now','localtime')),"
        "  updated_at TEXT NOT NULL DEFAULT (datetime('now','localtime'))"
        ")");
}

Task TaskRepository::fromRow(const drogon::orm::Row &row) const
{
    Task task;
    task.id = row["id"].as<long long>();
    task.title = row["title"].as<std::string>();
    task.description = row["description"].as<std::string>();
    task.done = row["done"].as<int>() != 0;
    task.createdAt = row["created_at"].as<std::string>();
    task.updatedAt = row["updated_at"].as<std::string>();
    return task;
}

std::vector<Task> TaskRepository::list(const std::optional<bool> &done)
{
    auto collect = [this](const drogon::orm::Result &result) {
        std::vector<Task> tasks;
        tasks.reserve(result.size());
        for (const auto &row : result) {
            tasks.push_back(fromRow(row));
        }
        return tasks;
    };

    if (done.has_value()) {
        return collect(db_->execSqlSync(selectSql() + " WHERE done = ? ORDER BY id DESC",
                                        *done ? 1 : 0));
    }
    return collect(db_->execSqlSync(selectSql() + " ORDER BY id DESC"));
}

std::optional<Task> TaskRepository::findById(long long id)
{
    auto result = db_->execSqlSync(selectSql() + " WHERE id = ? LIMIT 1", id);
    if (result.size() == 0) {
        return std::nullopt;
    }
    return fromRow(result[0]);
}

std::optional<Task> TaskRepository::create(const std::string &title,
                                           const std::string &description)
{
    auto result = db_->execSqlSync(
        "INSERT INTO tasks(title, description) VALUES(?, ?)", title, description);
    auto id = static_cast<long long>(result.insertId());
    return findById(id);
}

std::optional<Task> TaskRepository::replace(long long id,
                                            const std::string &title,
                                            const std::string &description,
                                            bool done)
{
    if (!findById(id).has_value()) {
        return std::nullopt;
    }

    db_->execSqlSync(
        "UPDATE tasks SET title = ?, description = ?, done = ?,"
        " updated_at = datetime('now','localtime') WHERE id = ?",
        title, description, done ? 1 : 0, id);

    return findById(id);
}

bool TaskRepository::remove(long long id)
{
    auto result = db_->execSqlSync("DELETE FROM tasks WHERE id = ?", id);
    return result.affectedRows() > 0;
}

}  // namespace o431
