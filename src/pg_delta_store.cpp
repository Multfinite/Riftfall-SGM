#include "riftfall/sgm/pg_delta_store.hpp"

#include "generated/world_.h"

#include <sqlpp11/postgresql/connection.h>
#include <sqlpp11/postgresql/connection_config.h>
#include <sqlpp11/sqlpp11.h>

#include <cstdlib>
#include <string>

namespace riftfall::sgm::db {
namespace {

struct ParsedDsn {
    std::string host{"127.0.0.1"};
    std::string user{"riftfall"};
    std::string password;
    std::string dbname{"riftfall_test"};
    unsigned int port{5432};
};

// Минимальный разбор postgresql://user:pass@host:port/db.
ParsedDsn parseDsn(const std::string& dsn) {
    ParsedDsn out;
    const std::string prefix = "postgresql://";
    size_t p = dsn.find(prefix);
    std::string rest = (p == std::string::npos) ? dsn : dsn.substr(p + prefix.size());
    size_t at = rest.rfind('@');
    std::string hostpart = rest;
    if (at != std::string::npos) {
        std::string creds = rest.substr(0, at);
        hostpart = rest.substr(at + 1);
        size_t colon = creds.find(':');
        out.user = colon == std::string::npos ? creds : creds.substr(0, colon);
        if (colon != std::string::npos) {
            out.password = creds.substr(colon + 1);
        }
    }
    size_t slash = hostpart.find('/');
    std::string hostport = slash == std::string::npos ? hostpart : hostpart.substr(0, slash);
    if (slash != std::string::npos) {
        out.dbname = hostpart.substr(slash + 1);
        if (auto q = out.dbname.find('?'); q != std::string::npos) {
            out.dbname = out.dbname.substr(0, q);
        }
    }
    size_t colon = hostport.find(':');
    out.host = colon == std::string::npos ? hostport : hostport.substr(0, colon);
    if (colon != std::string::npos) {
        try {
            out.port = static_cast<unsigned int>(std::stoul(hostport.substr(colon + 1)));
        } catch (...) {
            out.port = 5432;
        }
    }
    return out;
}

std::string envOrEmpty(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

} // namespace

struct PgDeltaStore::Impl {
    ParsedDsn parsed;
    std::unique_ptr<sqlpp::postgresql::connection> db;
};

PgDeltaStore& PgDeltaStore::instance() {
    static PgDeltaStore store;
    return store;
}

PgDeltaStore::PgDeltaStore() {
    dsn_ = envOrEmpty("SGM_PG_DSN");
    if (dsn_.empty()) {
        return;
    }
    try {
        impl_ = std::make_unique<Impl>();
        impl_->parsed = parseDsn(dsn_);
        auto cfg = std::make_shared<sqlpp::postgresql::connection_config>();
        cfg->host = impl_->parsed.host;
        cfg->dbname = impl_->parsed.dbname;
        cfg->user = impl_->parsed.user;
        cfg->password = impl_->parsed.password;
        cfg->port = impl_->parsed.port;
        impl_->db = std::make_unique<sqlpp::postgresql::connection>(cfg);
    } catch (...) {
        // Конфигурация/сеть недоступны: isEnabled() останется false,
        // HTTP-слой использует локальный JSONL-журнал.
        impl_.reset();
        dsn_.clear();
    }
}

PgDeltaStore::~PgDeltaStore() = default;

bool PgDeltaStore::isEnabled() const noexcept {
    // postgresql::connection бросает исключение при неудачном коннекте;
    // отдельного is_valid() в этой версии коннектора нет.
    return impl_ && impl_->db != nullptr;
}

std::string PgDeltaStore::appendDelta(const std::string& worldId, const nlohmann::json& rec) {
    if (!isEnabled()) {
        return "pg store disabled";
    }
    try {
        const auto& cause = rec.value("cause", nlohmann::json::object());
        const auto& actor = rec.value("actor", nlohmann::json::object());
        const auto& target = rec.value("target", nlohmann::json::object());

        riftfall_sgm_db::Deltas d;
        (*impl_->db)(sqlpp::insert_into(d).set(
            d.deltaId = rec.value("deltaId", std::string{}),
            d.tick = static_cast<std::int64_t>(rec.value("t", 0LL)),
            d.category = rec.value("category", std::string{}),
            d.actorKind = actor.value("kind", std::string{}),
            d.actorId = actor.value("id", std::string{}),
            d.causeKind = cause.value("kind", std::string{}),
            d.causeRef = cause.value("refId", std::string{}),
            d.reasonCode = cause.value("reasonCode", std::string{}),
            d.reasonText = cause.value("reasonText", std::string{}),
            d.targetKind = target.contains("slotOwner") ? std::string{"slot"} : std::string{"block"},
            // Координаты удобства: у slot-записей их нет, кладём 0; истинный
            // владелец слота и полный target сохраняются в payload_json.
            d.x = target.value("x", 0),
            d.y = target.value("y", 0),
            d.z = target.value("z", 0),
            d.payloadJson = target.dump(),
            d.supersedes = sqlpp::null,
            d.epoch = static_cast<std::int64_t>(rec.value("epoch", 0LL))));
        return {};
    } catch (const std::exception& e) {
        return e.what();
    }
}

} // namespace riftfall::sgm::db
