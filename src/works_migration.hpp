#pragma once

#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "lib/sqlite_loader.hpp"
#include "modules/individual/variant_mine.hpp"

namespace WorksMigration {

inline constexpr int schema_version = 1;

inline void check(sqlite3* db, int actual, int expected, const char* action) {
    if (actual != expected) {
        throw std::runtime_error(std::string(action) + " (SQLite " + std::to_string(actual) +
                                 "): " + sqlite3_errmsg(db));
    }
}

inline void execute(sqlite3* db, const char* sql) {
    check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr), SQLITE_OK, sql);
}

class Statement {
public:
    Statement(sqlite3* db, const char* sql) : db_(db) {
        check(db_, sqlite3_prepare_v2(db_, sql, -1, &stmt_, nullptr), SQLITE_OK, "prepare migration query");
    }

    ~Statement() { sqlite3_finalize(stmt_); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    void bind(int index, const std::string& value) {
        check(db_, sqlite3_bind_text(stmt_, index, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT),
              SQLITE_OK, "bind migration query");
    }

    bool next() {
        const int code = sqlite3_step(stmt_);
        if (code == SQLITE_ROW) return true;
        check(db_, code, SQLITE_DONE, "execute migration query");
        return false;
    }

    std::string text(int column = 0) const {
        const auto* value = sqlite3_column_text(stmt_, column);
        if (!value) return {};
        return {reinterpret_cast<const char*>(value), static_cast<std::size_t>(sqlite3_column_bytes(stmt_, column))};
    }

private:
    sqlite3* db_;
    sqlite3_stmt* stmt_ = nullptr;
};

inline std::string scalar(sqlite3* db, const char* sql) {
    Statement query(db, sql);
    if (!query.next()) throw std::runtime_error("Missing result from migration query");
    return query.text();
}

inline void make_backup(sqlite3* source, const std::filesystem::path& database_path) {
    namespace fs = std::filesystem;
    if (!sqlite_backup_available()) {
        throw std::runtime_error("SQLite Online Backup API is unavailable. Use a SQLite DLL with backup support.");
    }

    const auto root = database_path.parent_path() / "backups";
    fs::create_directories(root);
    const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
    fs::path directory;
    for (int attempt = 0; attempt < 100; ++attempt) {
        const auto candidate = root / ("rest-before-works-v1-" + std::to_string(stamp) + "-" +
                                       std::to_string(attempt));
        if (fs::create_directory(candidate)) {
            directory = candidate;
            break;
        }
    }
    if (directory.empty()) throw std::runtime_error("Cannot reserve a unique backup directory");

    const auto partial = directory / "rest.db.partial";
    const auto completed = directory / "rest.db";
    try {
        sqlite3* raw = nullptr;
        const int opened = sqlite3_open(partial.string().c_str(), &raw);
        const auto close_destination = [](sqlite3* connection) { sqlite3_close(connection); };
        std::unique_ptr<sqlite3, decltype(close_destination)> destination(raw, close_destination);
        if (opened != SQLITE_OK) throw std::runtime_error("Cannot open SQLite backup destination");

        // The source is the same connection that holds the read snapshot.
        // No write has been issued on that connection at this point.
        auto* backup = sqlite3_backup_init(destination.get(), "main", source, "main");
        if (!backup) throw std::runtime_error(sqlite3_errmsg(destination.get()));
        const int copied = sqlite3_backup_step(backup, -1);
        const int finished = sqlite3_backup_finish(backup);
        check(destination.get(), copied, SQLITE_DONE, "copy SQLite backup");
        check(destination.get(), finished, SQLITE_OK, "finish SQLite backup");
        if (scalar(destination.get(), "PRAGMA integrity_check;") != "ok") {
            throw std::runtime_error("SQLite backup failed integrity_check");
        }
        check(destination.get(), sqlite3_close(destination.get()), SQLITE_OK, "close SQLite backup");
        destination.release();
        fs::rename(partial, completed);
    } catch (...) {
        std::error_code cleanup_error;
        fs::remove_all(directory, cleanup_error);
        throw;
    }
    std::cout << "[DB] Verified backup: " << completed.string() << std::endl;
}

inline bool matches_transport(sqlite3* db, const std::string& input, const std::string& result) {
    const auto trip = TaskVariant::parse(input);
    if (!TaskVariant::validate(trip).empty()) return false;
    // Compare parsed fields, independent of JSON whitespace and key order.
    // The total node count rules out extra or duplicate keys.
    Statement matches(db, R"SQL(
        SELECT (SELECT count(*) FROM json_tree(?1)) = (SELECT count(*) FROM json_tree(?2))
           AND NOT EXISTS (
               SELECT fullkey, type, atom FROM json_tree(?2)
               EXCEPT
               SELECT fullkey, type, atom FROM json_tree(?1)
           );
    )SQL");
    matches.bind(1, result);
    matches.bind(2, TaskVariant::to_json(TaskVariant::calculate(trip)));
    return matches.next() && matches.text() == "1";
}

inline void classify_existing(sqlite3* db) {
    struct Update {
        std::string id;
        const char* type;
    };
    std::vector<Update> updates;
    {
        Statement rows(db, R"SQL(
            WITH clean AS (
                SELECT id,
                       CASE WHEN typeof(input_json) = 'text' AND instr(input_json,char(0)) = 0
                                 AND json_valid(input_json) THEN input_json ELSE '{}' END AS input,
                       CASE WHEN typeof(result_json) = 'text' AND instr(result_json,char(0)) = 0
                                 AND json_valid(result_json) THEN result_json ELSE '{}' END AS result
                FROM works WHERE calculation_type = 'unknown'
            )
            SELECT id, input, result,
                json_type(input) = 'object'
                AND (SELECT count(*) FROM json_each(input)) = 1
                AND json_type(input, '$.data') = 'array'
                AND json_array_length(input, '$.data') > 0
                AND NOT EXISTS (
                    SELECT 1 FROM json_each(input, '$.data')
                    WHERE type NOT IN ('integer', 'real') OR abs(CAST(atom AS REAL)) > 1.7976931348623157e308
                )
                AND json_type(result) = 'object'
                AND (SELECT count(*) FROM json_each(result)) = 6
                AND json_type(result, '$.count') = 'integer'
                AND json_extract(result, '$.count') = json_array_length(input, '$.data')
                AND json_type(result, '$.mean') IN ('integer', 'real')
                AND json_type(result, '$.median') IN ('integer', 'real')
                AND json_type(result, '$.mode') IN ('integer', 'real', 'null')
                AND json_type(result, '$.variance') IN ('integer', 'real')
                AND json_type(result, '$.std_deviation') IN ('integer', 'real')
                AND NOT EXISTS (
                    SELECT 1 FROM json_each(result)
                    WHERE type IN ('integer', 'real') AND abs(CAST(atom AS REAL)) > 1.7976931348623157e308
                ),
                json_type(input) = 'object' AND json_type(result, '$.tariff_label') = 'text'
            FROM clean;
        )SQL");
        while (rows.next()) {
            if (rows.text(3) == "1") {
                updates.push_back({rows.text(), "statistics"});
            } else if (rows.text(4) == "1" && matches_transport(db, rows.text(1), rows.text(2))) {
                updates.push_back({rows.text(), "transport_39"});
            }
        }
    }
    for (const auto& update : updates) {
        Statement write(db, "UPDATE works SET calculation_type=? WHERE id=?;");
        write.bind(1, update.type);
        write.bind(2, update.id);
        write.next();
    }
}

inline bool initialize(sqlite3* db, const std::filesystem::path& path, const char* schema) {
    bool transaction_open = false;
    try {
        execute(db, "PRAGMA busy_timeout=3000;");
        execute(db, "BEGIN;");
        transaction_open = true;
        const int version = std::stoi(scalar(db, "PRAGMA user_version;"));
        const bool has_works = scalar(db, "SELECT count(*) FROM sqlite_master WHERE type='table' AND name='works';") == "1";
        const bool has_type = scalar(db, "SELECT count(*) FROM pragma_table_info('works') WHERE name='calculation_type';") == "1";
        if (!((version == 0 && !has_type) || (version == schema_version && has_works && has_type))) {
            throw std::runtime_error("Unsupported or inconsistent database schema version");
        }
        if (scalar(db, "SELECT json_valid('{}') AND EXISTS (SELECT 1 FROM json_tree('{}'));") != "1") {
            throw std::runtime_error("SQLite JSON support is required");
        }
        if (version == 0) {
            if (has_works) {
                make_backup(db, path);
                // Upgrading the read transaction fails if a concurrent writer
                // invalidated this snapshot. No migration is committed then.
                execute(db, "ALTER TABLE works ADD COLUMN calculation_type TEXT NOT NULL DEFAULT 'unknown' "
                            "CHECK(calculation_type IN ('unknown','statistics','transport_39'));");
                classify_existing(db);
            }
            execute(db, schema);
            execute(db, "PRAGMA user_version=1;");
        }
        execute(db, "COMMIT;");
        return true;
    } catch (const std::exception& error) {
        if (transaction_open && sqlite3_exec(db, "ROLLBACK;", nullptr, nullptr, nullptr) != SQLITE_OK) {
            std::cerr << "[DB] SQLite rollback reported an error: " << sqlite3_errmsg(db) << std::endl;
        }
        std::cerr << "[DB] Initialization stopped: " << error.what() << std::endl;
        return false;
    }
}

} // namespace WorksMigration
