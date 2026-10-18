#include "app/SettingsDb.hpp"

#include <sqlite3.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace pictur {

namespace {

constexpr int kSchemaVersion = 1;

fs::path ExecutableDir()
{
    std::error_code ec;
    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::path() : exe.parent_path();
}

fs::path ConfigDir()
{
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    return (xdg && *xdg ? fs::path(xdg) : fs::path(home ? home : ".") / ".config") / "pictur";
}

// RAII prepared statement.
class Statement {
public:
    Statement(sqlite3* db, const char* sql)
    {
        if (db && sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr) != SQLITE_OK)
            std::fprintf(stderr, "pictur.db: %s\n", sqlite3_errmsg(db));
    }
    ~Statement() { sqlite3_finalize(stmt_); }
    explicit operator bool() const { return stmt_ != nullptr; }
    void Bind(int i, const std::string& s) { sqlite3_bind_text(stmt_, i, s.c_str(), int(s.size()), SQLITE_TRANSIENT); }
    void Bind(int i, int v) { sqlite3_bind_int(stmt_, i, v); }
    bool Step() { return stmt_ && sqlite3_step(stmt_) == SQLITE_ROW; }
    std::string Text(int col) const
    {
        const auto* t = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, col));
        return t ? std::string(t) : std::string();
    }

private:
    sqlite3_stmt* stmt_ = nullptr;
};

} // namespace

SettingsDb& Db()
{
    static SettingsDb db;
    return db;
}

SettingsDb::~SettingsDb()
{
    Close();
}

void SettingsDb::Close()
{
    if (db_)
        sqlite3_close(db_);
    db_ = nullptr;
}

bool SettingsDb::Exec(const char* sql) const
{
    char* error = nullptr;
    if (sqlite3_exec(db_, sql, nullptr, nullptr, &error) != SQLITE_OK) {
        std::fprintf(stderr, "pictur.db: %s\n", error ? error : "error");
        sqlite3_free(error);
        return false;
    }
    return true;
}

bool SettingsDb::Open()
{
    Close();
    std::error_code ec;
    const fs::path portable = ExecutableDir() / "pictur.db";
    portable_ = !ExecutableDir().empty() && fs::exists(portable, ec);
    const fs::path dir = portable_ ? ExecutableDir() : ConfigDir();
    if (!portable_)
        fs::create_directories(dir, ec);
    path_ = (dir / "pictur.db").string();

    if (sqlite3_open(path_.c_str(), &db_) != SQLITE_OK) {
        std::fprintf(stderr, "pictur.db: cannot open %s: %s\n", path_.c_str(), db_ ? sqlite3_errmsg(db_) : "out of memory");
        Close();
        return false;
    }
    sqlite3_busy_timeout(db_, 2000); // a second Pictur may be writing

    int version = 0;
    {
        Statement st(db_, "PRAGMA user_version");
        if (st.Step())
            version = std::atoi(st.Text(0).c_str());
    }
    if (version < 1) {
        Exec("BEGIN");
        Exec("CREATE TABLE IF NOT EXISTS settings(key TEXT PRIMARY KEY, value TEXT NOT NULL)");
        Exec("CREATE TABLE IF NOT EXISTS recent_files(position INTEGER PRIMARY KEY, path TEXT NOT NULL)");
        Exec(("PRAGMA user_version = " + std::to_string(kSchemaVersion)).c_str());
        Exec("COMMIT");
        // Settings from before the database.
        const fs::path old = ConfigDir() / "settings.txt";
        if (fs::exists(old, ec))
            ImportSettingsTxt(old.string());
    }
    return true;
}

void SettingsDb::ImportSettingsTxt(const std::string& file)
{
    std::ifstream in(file);
    std::vector<std::string> recent;
    Begin();
    for (std::string line; std::getline(in, line);) {
        const auto eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == "recent")
            recent.push_back(value);
        else if (key == "dir")
            Set("files.last_dir", value);
        else if (key == "fg" || key == "bg")
            Set("colors." + key, value);
        else if (key == "custom")
            Set("colors.custom", value);
    }
    SetRecentFiles(recent);
    Commit();
    std::fprintf(stderr, "pictur.db: imported %s\n", file.c_str());
}

std::optional<std::string> SettingsDb::Get(const std::string& key) const
{
    Statement st(db_, "SELECT value FROM settings WHERE key = ?1");
    if (!st)
        return std::nullopt;
    st.Bind(1, key);
    if (st.Step())
        return st.Text(0);
    return std::nullopt;
}

std::string SettingsDb::Get(const std::string& key, const std::string& fallback) const
{
    return Get(key).value_or(fallback);
}

void SettingsDb::Set(const std::string& key, const std::string& value)
{
    Statement st(db_, "INSERT INTO settings(key, value) VALUES(?1, ?2) ON CONFLICT(key) DO UPDATE SET value = excluded.value");
    if (!st)
        return;
    st.Bind(1, key);
    st.Bind(2, value);
    st.Step();
}

void SettingsDb::Remove(const std::string& key)
{
    Statement st(db_, "DELETE FROM settings WHERE key = ?1");
    if (!st)
        return;
    st.Bind(1, key);
    st.Step();
}

std::vector<std::pair<std::string, std::string>> SettingsDb::Prefixed(const std::string& prefix) const
{
    std::vector<std::pair<std::string, std::string>> out;
    // Range scan on the primary key: prefix <= key < prefix + U+FFFF.
    Statement st(db_, "SELECT key, value FROM settings WHERE key >= ?1 AND key < ?2 ORDER BY key");
    if (!st)
        return out;
    st.Bind(1, prefix);
    st.Bind(2, prefix + "\xEF\xBF\xBF");
    while (st.Step())
        out.emplace_back(st.Text(0), st.Text(1));
    return out;
}

std::vector<std::string> SettingsDb::RecentFiles() const
{
    std::vector<std::string> out;
    Statement st(db_, "SELECT path FROM recent_files ORDER BY position");
    while (st.Step())
        out.push_back(st.Text(0));
    return out;
}

void SettingsDb::SetRecentFiles(const std::vector<std::string>& paths)
{
    if (!db_)
        return;
    Exec("DELETE FROM recent_files");
    for (size_t i = 0; i < paths.size(); ++i) {
        Statement st(db_, "INSERT INTO recent_files(position, path) VALUES(?1, ?2)");
        st.Bind(1, int(i));
        st.Bind(2, paths[i]);
        st.Step();
    }
}

void SettingsDb::Begin()
{
    if (db_)
        Exec("BEGIN");
}

void SettingsDb::Commit()
{
    if (db_)
        Exec("COMMIT");
}

} // namespace pictur
