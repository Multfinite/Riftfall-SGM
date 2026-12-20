#pragma once

#include <nlohmann/json.hpp>

#include <memory>
#include <string>

namespace riftfall::sgm::db {

// Прямая запись дельт мира в PostgreSQL через sqlpp11 + postgresql-коннектор.
// Схема — статический C++ код, сгенерированный ddl2cpp из
// tools/world-sim/migrations/world_schema_tables.sql (include/generated/world_.h).
//
// Экземпляр создаётся только при заданном SGM_PG_DSN
// (postgresql://user:pass@host:port/db). Без DSN isEnabled()==false, и HTTP-слой
// использует локальный JSONL-журнал как запасной путь; внешний watcher для PG
// больше не требуется.
class PgDeltaStore {
public:
    static PgDeltaStore& instance();

    bool isEnabled() const noexcept;
    const std::string& dsn() const noexcept { return dsn_; }

    // Вставить одну валидированную дельту. Возвращает пустую строку при успехе,
    // иначе текст ошибки (вызов решает, писать ли локальный fallback).
    std::string appendDelta(const std::string& worldId, const nlohmann::json& rec);

private:
    PgDeltaStore();
    ~PgDeltaStore();
    PgDeltaStore(const PgDeltaStore&) = delete;
    PgDeltaStore& operator=(const PgDeltaStore&) = delete;

    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::string dsn_;
};

} // namespace riftfall::sgm::db
