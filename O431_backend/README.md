# O431_backend

Drogon + SQLite 的任务管理后端（REST CRUD）。

## 构建 / 运行

```bash
cd O431_backend
cmake -B build -S .
cmake --build build -j
./build/O431_backend          # 监听 0.0.0.0:5555
```

SQLite 文件默认是运行目录下的 `tasks.db`，可用环境变量覆盖：

```bash
O431_DB=/tmp/o431.db ./build/O431_backend
```

启动时会自动 `CREATE TABLE IF NOT EXISTS tasks (...)`。

## API

| 方法 | 路径 | 说明 | 请求体 |
|---|---|---|---|
| GET | `/api/tasks` | 列出任务（`?done=true\|false` 过滤） | — |
| GET | `/api/tasks/{id}` | 查询单个任务 | — |
| POST | `/api/tasks` | 新建任务 | `{"title":"...","description":"..."}` |
| PUT | `/api/tasks/{id}` | 全量更新 | `{"title":"...","description":"...","done":false}` |
| DELETE | `/api/tasks/{id}` | 删除任务 | — |
| GET | `/api/hello` | 示例接口 | — |
| GET | `/api/health` | 健康检查 | — |

响应为 JSON；出错时返回 `{"error":"..."}` 并带对应 HTTP 状态码（400 / 404 / 500）。

## 数据表

```sql
CREATE TABLE tasks (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  title       TEXT NOT NULL,
  description TEXT NOT NULL DEFAULT '',
  done        INTEGER NOT NULL DEFAULT 0,
  created_at  TEXT NOT NULL DEFAULT (datetime('now','localtime')),
  updated_at  TEXT NOT NULL DEFAULT (datetime('now','localtime'))
);
```

## 目录结构

```
O431_backend/
├── main.cc                      # 注册 SQLite、建表、CORS、启动
├── controllers/
│   ├── ApiController.{h,cc}     # hello / echo / health
│   └── TaskController.{h,cc}    # 任务 CRUD
└── models/
    ├── Task.{h,cc}              # 数据模型 + toJson
    └── TaskRepository.{h,cc}    # SQLite 数据访问
```
