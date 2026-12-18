#pragma once
/**
 * LittleFS mock — In-memory filesystem for testing.
 *
 * Drop-in replacement for ESP32 LittleFS.
 * Storage: files = map<path, bytes>, dirs = set<path>
 *
 * Test helpers (not on real ESP32):
 *   LittleFS.reset();                         // clear all
 *   LittleFS.writeFile("/path", "content");   // quick write
 *   std::string s = LittleFS.readFile("/p");  // quick read
 */
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <utility>

// ============ Path normalization ============

inline std::string fs_normalize(const char* path) {
    std::string p(path);
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    return p;
}

// Forward declaration
class LittleFSClass;
extern LittleFSClass LittleFS;

// ============ File Class ============

class File {
    friend class LittleFSClass;

    std::string m_path;
    std::vector<uint8_t>* m_data = nullptr;
    std::vector<uint8_t> m_writeData;
    size_t m_pos = 0;
    bool m_valid = false;
    bool m_isDir = false;
    bool m_writing = false;

    std::vector<std::string> m_entries;
    size_t m_entryIdx = 0;

public:
    File() = default;

    operator bool() const { return m_valid; }

    size_t size() const {
        if (m_data) return m_data->size();
        return 0;
    }

    void close();  // defined after LittleFSClass

    size_t read(uint8_t* buf, size_t len) {
        if (!m_data) return 0;
        size_t avail = m_data->size() - m_pos;
        size_t n = (len < avail) ? len : avail;
        if (n > 0) {
            memcpy(buf, m_data->data() + m_pos, n);
            m_pos += n;
        }
        return n;
    }

    size_t readBytes(char* buf, size_t len) {
        return read((uint8_t*)buf, len);
    }

    size_t write(const uint8_t* buf, size_t len) {
        if (!m_writing) return 0;
        m_writeData.insert(m_writeData.end(), buf, buf + len);
        return len;
    }

    size_t print(const char* s) {
        if (!s) return 0;
        return write((const uint8_t*)s, strlen(s));
    }

    size_t println(const char* s = "") {
        size_t n = print(s);
        n += write((const uint8_t*)"\n", 1);
        return n;
    }

    bool available() const {
        if (!m_data) return false;
        return m_pos < m_data->size();
    }

    bool isDirectory() const { return m_isDir; }

    File openNextFile();  // defined after LittleFSClass

    const char* name() const {
        size_t slash = m_path.rfind('/');
        if (slash != std::string::npos) return m_path.c_str() + slash + 1;
        return m_path.c_str();
    }

    const char* path() const { return m_path.c_str(); }
};

// ============ LittleFSClass ============

class LittleFSClass {
public:
    enum class Change : uint8_t { Write = 1, MakeDir, RemoveFile, RemoveDir };
    using ChangeHook = bool (*)(Change, const std::string&, const std::vector<uint8_t>*);
    using ReadHook = void (*)(const std::string&);

    // --- Internal storage ---
    std::map<std::string, std::vector<uint8_t>> files;
    std::set<std::string> dirs;
    bool mounted = false;

    // --- Standard ESP32 LittleFS API ---

    bool begin(bool formatOnFail = false, const char* basePath = "/littlefs", uint8_t maxOpenFiles = 10, const char* partitionLabel = nullptr) {
        mounted = true;
        return true;
    }

    bool exists(const char* path) {
        std::string p = fs_normalize(path);
        return dirs.count(p) > 0 || fileForRead(p) != nullptr;
    }

    File open(const char* path, const char* mode = "r") {
        std::string p = fs_normalize(path);
        File f;
        f.m_path = p;

        const bool writeDenied = mode && (mode[0] == 'w' || mode[0] == 'a') && !canWriteFile(p);
        if (writeDenied)
            return f;
        if (mode && mode[0] == 'w') {
            f.m_valid = true;
            f.m_writing = true;
            f.m_writeData.clear();
            return f;
        }
        if (mode && mode[0] == 'a') {
            f.m_valid = true;
            f.m_writing = true;
            if (const auto* bytes = fileForRead(p))
                f.m_writeData = *bytes;
            return f;
        }
        // Read mode
        if (dirs.count(p) > 0) {
            f.m_isDir = true;
            f.m_valid = true;
            f.m_entries = listDir(p.c_str());
            f.m_entryIdx = 0;
            return f;
        }
        f.m_data = fileForRead(p);
        f.m_valid = f.m_data != nullptr;
        return f;
    }

    bool mkdir(const char* path) {
        const auto p = fs_normalize(path);
        if (m_onChange && dirs.count(p) == 0) {
            const bool cannotCreateDirectory = !writablePath(p) || files.count(p) > 0 || !m_onChange(Change::MakeDir, p, nullptr);
            if (cannotCreateDirectory)
                return false;
            autoCreateParentDirs(p);
        }
        dirs.insert(p);
        return true;
    }

    bool remove(const char* path) {
        const auto p = fs_normalize(path);
        const bool cannotRemoveFile = m_onChange && files.count(p) > 0 && !m_onChange(Change::RemoveFile, p, nullptr);
        if (cannotRemoveFile)
            return false;
        files.erase(p);
        return true;
    }

    bool rmdir(const char* path) {
        const auto p = fs_normalize(path);
        if (m_onChange && dirs.count(p) > 0) {
            const bool cannotRemoveDirectory = !listDir(p.c_str()).empty() || !m_onChange(Change::RemoveDir, p, nullptr);
            if (cannotRemoveDirectory)
                return false;
        }
        dirs.erase(p);
        return true;
    }

    // The simulator attaches an optional persistence hook after loading the base files.
    void setChangeHook(ChangeHook hook) { m_onChange = hook; }
    void setReadHook(ReadHook hook) { m_onRead = hook; }

    std::vector<uint8_t>* fileForRead(const std::string& path) {
        auto it = files.find(path);
        if (it == files.end() && m_onRead) {
            m_onRead(path);
            it = files.find(path);
        }
        return it == files.end() ? nullptr : &it->second;
    }

    bool canWriteFile(const std::string& path) const {
        return !m_onChange || (dirs.count(path) == 0 && writablePath(path));
    }

    bool commitFile(const std::string& path, std::vector<uint8_t>&& data) {
        if (m_onChange) {
            const bool cannotWriteFile = !canWriteFile(path) || !m_onChange(Change::Write, path, &data);
            if (cannotWriteFile)
                return false;
            autoCreateParentDirs(path);
        }
        files[path] = std::move(data);
        return true;
    }

    size_t usedBytes() {
        size_t total = 0;
        for (auto& [k, data] : files) {
            total += data.size();
        }
        return total;
    }

    size_t totalBytes() { return 1000000; }

    // --- Test helpers (not on real ESP32) ---

    void reset() {
        files.clear();
        dirs.clear();
        mounted = false;
    }

    void writeFile(const char* path, const char* content) {
        std::string p = fs_normalize(path);
        size_t len = strlen(content);
        files[p] = std::vector<uint8_t>(content, content + len);
        autoCreateParentDirs(p);
    }

    void writeFile(const char* path, const uint8_t* data, size_t len) {
        std::string p = fs_normalize(path);
        files[p] = std::vector<uint8_t>(data, data + len);
        autoCreateParentDirs(p);
    }

    // Read entire file as string (returns "" if missing)
    std::string readFile(const char* path) {
        std::string p = fs_normalize(path);
        auto it = files.find(p);
        if (it == files.end()) return "";
        return std::string(it->second.begin(), it->second.end());
    }

    bool fileExists(const char* path) {
        return files.count(fs_normalize(path)) > 0;
    }

    // List immediate children of a directory
    std::vector<std::string> listDir(const char* dirPath) {
        std::vector<std::string> result;
        std::string prefix(dirPath);
        if (!prefix.empty() && prefix.back() != '/') prefix += '/';

        std::set<std::string> seen;

        for (auto& [path, data] : files) {
            if (path.size() > prefix.size() && path.substr(0, prefix.size()) == prefix) {
                size_t slash = path.find('/', prefix.size());
                std::string child = (slash == std::string::npos) ? path : path.substr(0, slash);
                if (seen.insert(child).second) result.push_back(child);
            }
        }

        for (auto& d : dirs) {
            if (d.size() > prefix.size() && d.substr(0, prefix.size()) == prefix) {
                size_t slash = d.find('/', prefix.size());
                std::string child = (slash == std::string::npos) ? d : d.substr(0, slash);
                if (seen.insert(child).second) result.push_back(child);
            }
        }

        return result;
    }

private:
    ChangeHook m_onChange = nullptr;
    ReadHook m_onRead = nullptr;

    bool writablePath(const std::string& path) const {
        if (path.empty() || path.back() == '/')
            return false;
        for (auto i = path.find('/', 1); i != std::string::npos; i = path.find('/', i + 1)) {
            if (files.count(path.substr(0, i)) > 0)
                return false;
        }
        return true;
    }

    void autoCreateParentDirs(const std::string& p) {
        for (size_t i = 1; i < p.size(); i++) {
            if (p[i] == '/') {
                dirs.insert(p.substr(0, i));
            }
        }
    }
};

// ============ Deferred File methods ============

inline void File::close() {
    if (m_writing && m_valid)
        LittleFS.commitFile(m_path, std::move(m_writeData));
    m_valid = false;
    m_data = nullptr;
}

inline File File::openNextFile() {
    if (!m_isDir || m_entryIdx >= m_entries.size()) return File();
    const std::string& entry = m_entries[m_entryIdx++];
    if (LittleFS.dirs.count(entry) > 0) {
        File f;
        f.m_path = entry;
        f.m_isDir = true;
        f.m_valid = true;
        f.m_entries = LittleFS.listDir(entry.c_str());
        f.m_entryIdx = 0;
        return f;
    }
    File f;
    f.m_path = entry;
    auto it = LittleFS.files.find(entry);
    if (it != LittleFS.files.end()) {
        f.m_data = &it->second;
        f.m_valid = true;
    }
    return f;
}
