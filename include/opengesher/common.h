#pragma once

#ifndef OPENGESHER_VERSION
#define OPENGESHER_VERSION "0.4.1"
#endif

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <memory>
#include <unordered_map>
#include <map>
#include <functional>
#include <mutex>
#include <atomic>
#include <optional>
#include <variant>
#include <algorithm>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <chrono>

namespace og {

enum class LogLevel {
    Verbose = 0,
    Debug   = 1,
    Info    = 2,
    Warn    = 3,
    Error   = 4
};

struct LogEntry {
    LogLevel level;
    std::string tag;
    std::string message;
    uint64_t timestamp_ms;
};

class Logger {
public:
    static Logger& instance() {
        static Logger inst;
        return inst;
    }

    void log(LogLevel lvl, const std::string& tag, const std::string& msg) {
        std::lock_guard<std::mutex> lk(mu_);
        auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        LogEntry e{lvl, tag, msg, static_cast<uint64_t>(now)};
        entries_.push_back(e);
        if (entries_.size() > 5000) {
            entries_.erase(entries_.begin(), entries_.begin() + 1000);
        }
        const char* c = "VDIWE";
        char lvl_ch = c[static_cast<int>(lvl)];
        if (lvl >= min_level_) {
            std::fprintf(stderr, "[%c/%s] %s\n", lvl_ch, tag.c_str(), msg.c_str());
        }
        if (live_file_.is_open()) {
            live_file_ << "[" << e.timestamp_ms << "] [" << lvl_ch << "/" << tag << "] " << msg << "\n";
            live_file_.flush();
        }
        if (callback_) callback_(e);
    }

    void set_min_level(LogLevel lvl) { min_level_ = lvl; }
    void set_callback(std::function<void(const LogEntry&)> cb) {
        std::lock_guard<std::mutex> lk(mu_);
        callback_ = std::move(cb);
    }

    bool set_live_log_file(const std::filesystem::path& path) {
        std::lock_guard<std::mutex> lk(mu_);
        live_file_.close();
        live_file_.open(path, std::ios::out | std::ios::trunc);
        return live_file_.is_open();
    }

    bool export_to_file(const std::filesystem::path& path, const std::string& header_info = "") const {
        std::lock_guard<std::mutex> lk(mu_);
        std::ofstream out(path, std::ios::out | std::ios::trunc);
        if (!out) return false;
        out << "=== ShvungUp v" << OPENGESHER_VERSION << " Diagnostic & Logcat Export ===\n";
        if (!header_info.empty()) out << header_info << "\n";
        out << "Total buffered log entries: " << entries_.size() << "\n";
        out << "------------------------------------------------------------\n";
        const char* c = "VDIWE";
        for (const auto& e : entries_) {
            out << "[" << e.timestamp_ms << "] [" << c[static_cast<int>(e.level)]
                << "/" << e.tag << "] " << e.message << "\n";
        }
        return true;
    }

    std::vector<LogEntry> recent(size_t max_count = 200) const {
        std::lock_guard<std::mutex> lk(mu_);
        if (entries_.size() <= max_count) return entries_;
        return std::vector<LogEntry>(entries_.end() - max_count, entries_.end());
    }

private:
    mutable std::mutex mu_;
    std::vector<LogEntry> entries_;
    LogLevel min_level_ = LogLevel::Info;
    std::ofstream live_file_;
    std::function<void(const LogEntry&)> callback_;
};

#define OG_LOGV(tag, msg) ::og::Logger::instance().log(::og::LogLevel::Verbose, tag, msg)
#define OG_LOGD(tag, msg) ::og::Logger::instance().log(::og::LogLevel::Debug, tag, msg)
#define OG_LOGI(tag, msg) ::og::Logger::instance().log(::og::LogLevel::Info, tag, msg)
#define OG_LOGW(tag, msg) ::og::Logger::instance().log(::og::LogLevel::Warn, tag, msg)
#define OG_LOGE(tag, msg) ::og::Logger::instance().log(::og::LogLevel::Error, tag, msg)

// Little-endian safe binary readers
inline uint8_t read_u8(const uint8_t* p) { return p[0]; }
inline uint16_t read_u16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}
inline int16_t read_i16(const uint8_t* p) { return static_cast<int16_t>(read_u16(p)); }
inline uint32_t read_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}
inline int32_t read_i32(const uint8_t* p) { return static_cast<int32_t>(read_u32(p)); }
inline uint64_t read_u64(const uint8_t* p) {
    return static_cast<uint64_t>(read_u32(p)) | (static_cast<uint64_t>(read_u32(p + 4)) << 32);
}

// UTF-8 <-> UTF-16 helpers (portable, no Windows header required in common.h)
inline std::wstring utf8_to_wide(const std::string& utf8) {
    std::wstring out;
    size_t i = 0;
    while (i < utf8.size()) {
        uint32_t cp = 0;
        uint8_t c = static_cast<uint8_t>(utf8[i]);
        if (c < 0x80) { cp = c; i += 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
            cp = ((c & 0x1F) << 6) | (static_cast<uint8_t>(utf8[i + 1]) & 0x3F);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
            cp = ((c & 0x0F) << 12) | ((static_cast<uint8_t>(utf8[i + 1]) & 0x3F) << 6) |
                 (static_cast<uint8_t>(utf8[i + 2]) & 0x3F);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
            cp = ((c & 0x07) << 18) | ((static_cast<uint8_t>(utf8[i + 1]) & 0x3F) << 12) |
                 ((static_cast<uint8_t>(utf8[i + 2]) & 0x3F) << 6) |
                 (static_cast<uint8_t>(utf8[i + 3]) & 0x3F);
            i += 4;
        } else {
            cp = 0xFFFD;
            i += 1;
        }
        if (cp <= 0xFFFF) {
            out.push_back(static_cast<wchar_t>(cp));
        } else {
            cp -= 0x10000;
            out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
        }
    }
    return out;
}

inline std::string wide_to_utf8(const std::wstring& w) {
    std::string out;
    for (size_t i = 0; i < w.size(); ++i) {
        uint32_t cp = static_cast<uint16_t>(w[i]);
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < w.size()) {
            uint32_t low = static_cast<uint16_t>(w[++i]);
            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
        }
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

// Safe C++20 UTF-8 -> std::filesystem::path helper (zero deprecation warnings, full Hebrew path support)
inline std::filesystem::path fs_path(const std::string& utf8) {
    return std::filesystem::path(utf8_to_wide(utf8));
}

} // namespace og
