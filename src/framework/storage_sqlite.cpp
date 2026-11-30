#include "opengesher/framework.h"
#include <cctype>

namespace og {

// ============================================================================
// SharedPreferences XML Store
// ============================================================================
SharedPrefsStore::SharedPrefsStore(const std::string& app_data_dir, const std::string& name) {
    std::string dir = app_data_dir + "/shared_prefs";
    std::filesystem::create_directories(fs_path(dir));
    file_path_ = dir + "/" + name + ".xml";
}

void SharedPrefsStore::load() {
    values_.clear();
    std::ifstream f(fs_path(file_path_));
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        auto eq = line.find('=');
        if (eq != std::string::npos) {
            values_[line.substr(0, eq)] = line.substr(eq + 1);
        }
    }
}

void SharedPrefsStore::save() {
    std::ofstream f(fs_path(file_path_), std::ios::trunc);
    if (!f) return;
    for (const auto& [k, v] : values_) {
        f << k << "=" << v << "\n";
    }
}

std::string SharedPrefsStore::get_string(const std::string& key, const std::string& def) const {
    auto it = values_.find(key);
    return it != values_.end() ? it->second : def;
}
int32_t SharedPrefsStore::get_int(const std::string& key, int32_t def) const {
    auto it = values_.find(key);
    if (it == values_.end()) return def;
    try { return std::stoi(it->second); } catch (...) { return def; }
}
bool SharedPrefsStore::get_bool(const std::string& key, bool def) const {
    auto it = values_.find(key);
    if (it == values_.end()) return def;
    return it->second == "true" || it->second == "1";
}
void SharedPrefsStore::put_string(const std::string& key, const std::string& val) { values_[key] = val; }
void SharedPrefsStore::put_int(const std::string& key, int32_t val) { values_[key] = std::to_string(val); }
void SharedPrefsStore::put_bool(const std::string& key, bool val) { values_[key] = val ? "true" : "false"; }
void SharedPrefsStore::remove(const std::string& key) { values_.erase(key); }
void SharedPrefsStore::clear() { values_.clear(); }

// ============================================================================
// Embedded SQLite-Compatible Relational Engine (Zero External Dependencies)
// ============================================================================
static std::string trim_str(const std::string& s) {
    size_t l = 0, r = s.size();
    while (l < r && std::isspace(static_cast<unsigned char>(s[l]))) ++l;
    while (r > l && std::isspace(static_cast<unsigned char>(s[r - 1]))) --r;
    return s.substr(l, r - l);
}

static std::string to_upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

static std::string unquote(const std::string& s) {
    std::string t = trim_str(s);
    if (t.size() >= 2 && ((t.front() == '\'' && t.back() == '\'') || (t.front() == '"' && t.back() == '"'))) {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

static std::vector<std::string> split_csv(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    bool in_sq = false, in_dq = false;
    for (char c : s) {
        if (c == '\'' && !in_dq) in_sq = !in_sq;
        else if (c == '"' && !in_sq) in_dq = !in_dq;
        if (c == ',' && !in_sq && !in_dq) {
            out.push_back(trim_str(cur));
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!trim_str(cur).empty()) out.push_back(trim_str(cur));
    return out;
}

bool EmbeddedSqlDatabase::open(const std::string& db_path) {
    db_path_ = db_path;
    open_ = true;
    load_from_disk();
    return true;
}

void EmbeddedSqlDatabase::close() {
    if (open_) {
        persist();
        open_ = false;
    }
}

void EmbeddedSqlDatabase::persist() {
    if (db_path_.empty()) return;
    std::ofstream f(fs_path(db_path_), std::ios::binary | std::ios::trunc);
    if (!f) return;
    f << "OGDB1\n";
    for (const auto& [name, tbl] : tables_) {
        f << "TABLE|" << tbl.name;
        for (const auto& c : tbl.columns) f << "|" << c;
        f << "\n";
        for (const auto& r : tbl.rows) {
            f << "ROW";
            for (const auto& v : r) f << "|" << v;
            f << "\n";
        }
    }
}

void EmbeddedSqlDatabase::load_from_disk() {
    tables_.clear();
    std::ifstream f(fs_path(db_path_), std::ios::binary);
    if (!f) return;
    std::string line, cur_table;
    if (!std::getline(f, line) || line.rfind("OGDB1", 0) != 0) return;

    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> parts;
        size_t pos = 0;
        while (true) {
            auto bar = line.find('|', pos);
            if (bar == std::string::npos) { parts.push_back(line.substr(pos)); break; }
            parts.push_back(line.substr(pos, bar - pos));
            pos = bar + 1;
        }
        if (parts.size() >= 2 && parts[0] == "TABLE") {
            Table t;
            t.name = parts[1];
            for (size_t i = 2; i < parts.size(); ++i) t.columns.push_back(parts[i]);
            cur_table = t.name;
            tables_[cur_table] = std::move(t);
        } else if (parts.size() >= 1 && parts[0] == "ROW" && !cur_table.empty()) {
            std::vector<std::string> row(parts.begin() + 1, parts.end());
            tables_[cur_table].rows.push_back(std::move(row));
        }
    }
}

SqlResult EmbeddedSqlDatabase::exec(const std::string& raw_sql) {
    SqlResult res;
    std::string sql = trim_str(raw_sql);
    if (!sql.empty() && sql.back() == ';') sql.pop_back();
    std::string up = to_upper(sql);

    if (up.rfind("CREATE TABLE", 0) == 0) {
        auto lp = sql.find('(');
        auto rp = sql.rfind(')');
        if (lp == std::string::npos || rp == std::string::npos) { res.ok = false; return res; }
        std::string head = trim_str(sql.substr(12, lp - 12));
        std::string hup = to_upper(head);
        auto ine = hup.find("IF NOT EXISTS");
        if (ine != std::string::npos) head = trim_str(head.substr(ine + 13));
        std::string tname = unquote(head);

        if (tables_.find(tname) == tables_.end()) {
            Table t;
            t.name = tname;
            for (const auto& def : split_csv(sql.substr(lp + 1, rp - lp - 1))) {
                auto sp = def.find_first_of(" \t");
                t.columns.push_back(unquote(sp == std::string::npos ? def : def.substr(0, sp)));
            }
            tables_[tname] = std::move(t);
            persist();
        }
        return res;
    }

    if (up.rfind("INSERT INTO", 0) == 0) {
        auto val_pos = up.find("VALUES");
        if (val_pos == std::string::npos) { res.ok = false; return res; }
        std::string target = trim_str(sql.substr(11, val_pos - 11));
        std::vector<std::string> explicit_cols;
        auto lp = target.find('(');
        std::string tname = target;
        if (lp != std::string::npos) {
            tname = trim_str(target.substr(0, lp));
            auto rp = target.rfind(')');
            explicit_cols = split_csv(target.substr(lp + 1, rp - lp - 1));
        }
        tname = unquote(tname);
        auto it = tables_.find(tname);
        if (it == tables_.end()) { res.ok = false; res.error = "No such table: " + tname; return res; }

        auto vlp = sql.find('(', val_pos);
        auto vrp = sql.rfind(')');
        auto vals = split_csv(sql.substr(vlp + 1, vrp - vlp - 1));
        std::vector<std::string> row(it->second.columns.size(), "");
        if (explicit_cols.empty()) {
            for (size_t i = 0; i < vals.size() && i < row.size(); ++i) row[i] = unquote(vals[i]);
        } else {
            for (size_t i = 0; i < explicit_cols.size() && i < vals.size(); ++i) {
                std::string cn = unquote(explicit_cols[i]);
                for (size_t c = 0; c < it->second.columns.size(); ++c) {
                    if (it->second.columns[c] == cn) { row[c] = unquote(vals[i]); break; }
                }
            }
        }
        it->second.rows.push_back(std::move(row));
        res.last_insert_rowid = static_cast<int64_t>(it->second.rows.size());
        res.rows_affected = 1;
        persist();
        return res;
    }

    if (up.rfind("SELECT", 0) == 0) {
        auto from_pos = up.find(" FROM ");
        if (from_pos == std::string::npos) { res.ok = false; return res; }
        std::string col_part = trim_str(sql.substr(6, from_pos - 6));
        std::string rest = trim_str(sql.substr(from_pos + 6));
        std::string rest_up = to_upper(rest);
        std::string where_clause;
        auto where_pos = rest_up.find(" WHERE ");
        std::string tname = (where_pos == std::string::npos) ? rest : trim_str(rest.substr(0, where_pos));
        if (where_pos != std::string::npos) where_clause = trim_str(rest.substr(where_pos + 7));
        std::vector<std::string> cols;
        if (col_part != "*") cols = split_csv(col_part);
        return query(unquote(tname), cols, where_clause);
    }

    if (up.rfind("DELETE FROM", 0) == 0) {
        std::string rest = trim_str(sql.substr(11));
        auto sp = rest.find(' ');
        std::string tname = unquote(sp == std::string::npos ? rest : rest.substr(0, sp));
        auto it = tables_.find(tname);
        if (it != tables_.end()) {
            res.rows_affected = static_cast<int64_t>(it->second.rows.size());
            it->second.rows.clear();
            persist();
        }
        return res;
    }

    if (up.rfind("DROP TABLE", 0) == 0) {
        std::string rest = trim_str(sql.substr(10));
        std::string rup = to_upper(rest);
        auto ie = rup.find("IF EXISTS");
        if (ie != std::string::npos) rest = trim_str(rest.substr(ie + 9));
        tables_.erase(unquote(rest));
        persist();
        return res;
    }

    return res;
}

SqlResult EmbeddedSqlDatabase::query(const std::string& table,
                                     const std::vector<std::string>& cols,
                                     const std::string& where_clause) {
    SqlResult res;
    auto it = tables_.find(table);
    if (it == tables_.end()) {
        res.ok = false;
        res.error = "No such table: " + table;
        return res;
    }
    const auto& t = it->second;
    std::vector<size_t> col_indices;
    if (cols.empty()) {
        res.columns = t.columns;
        for (size_t i = 0; i < t.columns.size(); ++i) col_indices.push_back(i);
    } else {
        for (const auto& cn : cols) {
            std::string clean = unquote(cn);
            for (size_t i = 0; i < t.columns.size(); ++i) {
                if (t.columns[i] == clean) {
                    res.columns.push_back(clean);
                    col_indices.push_back(i);
                    break;
                }
            }
        }
    }

    // Simple WHERE col = 'val' evaluator
    std::string w_col, w_val;
    if (!where_clause.empty()) {
        auto eq = where_clause.find('=');
        if (eq != std::string::npos) {
            w_col = unquote(where_clause.substr(0, eq));
            w_val = unquote(where_clause.substr(eq + 1));
        }
    }

    for (const auto& r : t.rows) {
        if (!w_col.empty()) {
            bool match = false;
            for (size_t i = 0; i < t.columns.size() && i < r.size(); ++i) {
                if (t.columns[i] == w_col && r[i] == w_val) { match = true; break; }
            }
            if (!match) continue;
        }
        SqlRow sr;
        sr.columns = res.columns;
        for (size_t idx : col_indices) {
            sr.values.push_back(idx < r.size() ? r[idx] : "");
        }
        res.rows.push_back(std::move(sr));
    }
    return res;
}

int64_t EmbeddedSqlDatabase::insert(const std::string& table,
                                    const std::unordered_map<std::string, std::string>& kv) {
    auto it = tables_.find(table);
    if (it == tables_.end()) return -1;
    std::vector<std::string> row(it->second.columns.size(), "");
    for (size_t i = 0; i < it->second.columns.size(); ++i) {
        auto kit = kv.find(it->second.columns[i]);
        if (kit != kv.end()) row[i] = kit->second;
    }
    it->second.rows.push_back(std::move(row));
    persist();
    return static_cast<int64_t>(it->second.rows.size());
}

} // namespace og
