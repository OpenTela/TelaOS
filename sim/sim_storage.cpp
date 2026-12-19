#include "sim_storage.h"
#include "sim_heap.h"
#include "sim_host_path.h"
#include "sim_preview.h"
#include "sim_stack.h"

#include "LittleFS.h"

#include <array>
#include <cstdio>
#include <fstream>
#include <limits>
#include <map>
#include <system_error>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
using Change = LittleFSClass::Change;

struct Entry {
    Change change = Change::Write;
    std::vector<uint8_t> bytes;
    bool hideStockChildren = false;
};

struct Profile {
    fs::path directory;
    std::map<std::string, Entry> entries;
    bool healthy = true;

#ifdef _WIN32
    HANDLE lock = INVALID_HANDLE_VALUE;

    bool acquire(const fs::path& path) {
        lock = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        return lock != INVALID_HANDLE_VALUE;
    }

    ~Profile() {
        if (lock != INVALID_HANDLE_VALUE)
            CloseHandle(lock);
    }
#else
    int lock = -1;

    bool acquire(const fs::path& path) {
        lock = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
        return lock >= 0 && flock(lock, LOCK_EX | LOCK_NB) == 0;
    }

    ~Profile() {
        if (lock >= 0)
            close(lock);
    }
#endif
};

Profile g_profile;

// Binary format v1: magic, little-endian uint32 entry count, then for each entry a change
// byte and two little-endian uint32 lengths followed by the virtual path and file bytes.
// The high bit of the change byte retains directory deletion when the path is reused.
constexpr std::array<uint8_t, 8> kMagic{'T', 'E', 'L', 'A', '-', 'F', 'S', 1};
constexpr uint8_t kHideStockChildren = 0x80;
constexpr size_t kEntryHeaderSize = 1 + 2 * sizeof(uint32_t);
constexpr auto kMaxFieldSize = std::numeric_limits<uint32_t>::max();

bool fail(const char* message, const fs::path& path) {
    std::fprintf(stderr, "[sim] Storage: %s (%s)\n", message, Sim::pathUtf8(path).c_str());
    g_profile.healthy = false;
    return false;
}

bool readBytes(std::ifstream& in, uintmax_t& remaining, void* data, size_t size) {
    if (size > remaining)
        return false;
    remaining -= size;
    return size == 0 || static_cast<bool>(in.read(static_cast<char*>(data), size));
}

bool readU32(std::ifstream& in, uintmax_t& remaining, uint32_t& value) {
    std::array<uint8_t, 4> b{};
    if (!readBytes(in, remaining, b.data(), b.size()))
        return false;
    value = uint32_t(b[0]) | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16) | (uint32_t(b[3]) << 24);
    return true;
}

bool validPath(const std::string& path) {
    return !path.empty() && path.back() != '/' && path.find('\0') == std::string::npos;
}

bool readEntry(std::ifstream& in, uintmax_t& remaining) {
    uint8_t flags = 0;
    uint32_t pathSize = 0;
    uint32_t dataSize = 0;
    const bool invalidHeader = !readBytes(in, remaining, &flags, sizeof(flags)) ||
        !readU32(in, remaining, pathSize) || !readU32(in, remaining, dataSize);
    if (invalidHeader)
        return false;
    const uint8_t change = flags & ~kHideStockChildren;
    const bool invalidEntry = change < uint8_t(Change::Write) || change > uint8_t(Change::RemoveDir) ||
        (change != uint8_t(Change::Write) && dataSize != 0) || pathSize == 0 ||
        uintmax_t(pathSize) + dataSize > remaining;
    if (invalidEntry)
        return false;

    std::string path(pathSize, '\0');
    const bool invalidPath = !readBytes(in, remaining, path.data(), path.size()) || !validPath(path);
    if (invalidPath)
        return false;
    Entry entry{static_cast<Change>(change), std::vector<uint8_t>(dataSize), (flags & kHideStockChildren) != 0};
    const bool hasData = readBytes(in, remaining, entry.bytes.data(), entry.bytes.size());
    if (!hasData)
        return false;
    return g_profile.entries.emplace(std::move(path), std::move(entry)).second;
}

bool load(const fs::path& path, uintmax_t size) {
    std::ifstream in(path, std::ios::binary);
    std::array<uint8_t, kMagic.size()> magic{};
    uint32_t count = 0;
    const bool invalidHeader = !readBytes(in, size, magic.data(), magic.size()) || magic != kMagic ||
        !readU32(in, size, count) || count > size / kEntryHeaderSize;
    if (invalidHeader)
        return false;
    for (uint32_t i = 0; i < count; ++i) {
        if (!readEntry(in, size))
            return false;
    }
    return size == 0 && in.peek() == std::char_traits<char>::eof() && !in.bad();
}

bool writeBytes(FILE* out, const void* data, size_t size) {
    return size == 0 || std::fwrite(data, 1, size, out) == size;
}

bool writeU32(FILE* out, uint32_t value) {
    const std::array<uint8_t, 4> bytes{uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24)};
    return writeBytes(out, bytes.data(), bytes.size());
}

bool writeEntry(FILE* out, const std::string& path, const Entry& entry) {
    const uint8_t flags = static_cast<uint8_t>(entry.change) | (entry.hideStockChildren ? kHideStockChildren : 0);
    return path.size() <= kMaxFieldSize && entry.bytes.size() <= kMaxFieldSize &&
           writeBytes(out, &flags, sizeof(flags)) && writeU32(out, uint32_t(path.size())) &&
           writeU32(out, uint32_t(entry.bytes.size())) && writeBytes(out, path.data(), path.size()) &&
           writeBytes(out, entry.bytes.data(), entry.bytes.size());
}

bool writeEntries(FILE* out) {
    const bool cannotWriteHeader = g_profile.entries.size() > kMaxFieldSize || !writeBytes(out, kMagic.data(), kMagic.size()) ||
        !writeU32(out, uint32_t(g_profile.entries.size()));
    if (cannotWriteHeader)
        return false;
    for (const auto& [path, entry] : g_profile.entries) {
        if (!writeEntry(out, path, entry))
            return false;
    }
    return true;
}

bool writeTemp(const fs::path& path) {
#ifdef _WIN32
    const int fd = _wopen(path.c_str(), _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    const int fd = open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
#endif
    if (fd < 0)
        return false;
    FILE* out = fdopen(fd, "wb");
    if (!out) {
        close(fd);
        return false;
    }
    bool written = writeEntries(out) && std::fflush(out) == 0;
#ifdef _WIN32
    written = written && _commit(fd) == 0;
#else
    written = written && fsync(fd) == 0;
#endif
    return std::fclose(out) == 0 && written;
}

bool replaceSnapshot(const fs::path& temp, const fs::path& path) {
#ifdef _WIN32
    return MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    std::error_code ec;
    fs::rename(temp, path, ec);
    if (ec)
        return false;

    // At this point the new snapshot is visible. Report sync errors without rolling back memory.
    const auto directory = path.parent_path();
    const int fd = open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        fail("cannot open profile directory to sync", directory);
    } else {
        if (fsync(fd) != 0)
            fail("cannot sync profile directory", directory);
        close(fd);
    }
    return true;
#endif
}

bool save() {
    const auto temp = g_profile.directory / "littlefs.tmp";
    const auto path = g_profile.directory / "littlefs.bin";
    std::error_code ec;
    const auto status = fs::symlink_status(temp, ec);
    const bool cannotRemoveTemp = fs::exists(status) && (!fs::is_regular_file(status) || !fs::remove(temp, ec));
    if (cannotRemoveTemp)
        return fail("cannot clear temporary snapshot", temp);
    if (!writeTemp(temp))
        return fail("cannot write temporary snapshot", temp);
    if (!replaceSnapshot(temp, path))
        return fail("cannot replace profile snapshot", path);
    return true;
}

bool persist(Change change, const std::string& path, const std::vector<uint8_t>* data) {
    if (!g_profile.healthy)
        return false;
    if (!validPath(path))
        return fail("invalid LittleFS path", g_profile.directory);

    Entry entry{change, data ? *data : std::vector<uint8_t>{}};
    auto old = g_profile.entries.extract(path);
    if (!old.empty())
        entry.hideStockChildren = old.mapped().hideStockChildren || old.mapped().change == Change::RemoveDir;
    g_profile.entries.emplace(path, std::move(entry));
    if (save())
        return true;
    g_profile.entries.erase(path);
    g_profile.entries.insert(std::move(old));
    return false;
}

bool onChange(Change change, const std::string& path, const std::vector<uint8_t>* data) {
    if (SimPreview::isPath(path))
        return true;
    struct Request {
        Change change;
        const std::string& path;
        const std::vector<uint8_t>* data;
        bool saved = false;
    } request{change, path, data};
    SimStack::onHost([&request] {
        SimHeap::Host host;
        request.saved = persist(request.change, request.path, request.data);
    });
    return request.saved;
}

void clearPath(const std::string& path) {
    const std::string prefix = path + '/';
    std::erase_if(LittleFS.files, [&](const auto& file) { return file.first == path || file.first.starts_with(prefix); });
    std::erase_if(LittleFS.dirs, [&](const auto& dir) { return dir == path || dir.starts_with(prefix); });
}

void restore() {
    // Parent paths sort before their children. On a type collision, the profile wins.
    for (const auto& [path, entry] : g_profile.entries) {
        if (entry.hideStockChildren)
            clearPath(path);
        switch (entry.change) {
            case Change::Write:
            case Change::MakeDir:
                for (auto i = path.find('/', 1); i != std::string::npos; i = path.find('/', i + 1)) {
                    const auto parent = path.substr(0, i);
                    LittleFS.files.erase(parent);
                    LittleFS.dirs.insert(parent);
                }
                if (entry.change == Change::Write) {
                    clearPath(path);
                    LittleFS.files.emplace(path, entry.bytes);
                } else {
                    LittleFS.files.erase(path);
                    LittleFS.dirs.insert(path);
                }
                break;
            case Change::RemoveFile:
                LittleFS.files.erase(path);
                break;
            case Change::RemoveDir:
                clearPath(path);
                break;
        }
    }
}

}  // namespace

namespace SimStorage {

bool mount(const fs::path& directory) {
    g_profile.directory = directory;
    std::error_code ec;
    fs::create_directories(directory, ec);
    if (ec)
        return fail("cannot create profile directory", directory);
    const auto lock = directory / "littlefs.lock";
    if (!g_profile.acquire(lock))
        return fail("cannot lock profile; check permissions or close the other simulator", lock);

    const auto snapshot = directory / "littlefs.bin";
    const auto status = fs::symlink_status(snapshot, ec);
    if (ec && ec != std::errc::no_such_file_or_directory)
        return fail("cannot inspect profile snapshot", snapshot);
    if (fs::exists(status)) {
        if (!fs::is_regular_file(status))
            return fail("profile snapshot must be a regular file", snapshot);
        const auto size = fs::file_size(snapshot, ec);
        if (ec || !load(snapshot, size))
            return fail("cannot read profile snapshot", snapshot);
        restore();
    }
    LittleFS.setChangeHook(onChange);
    return true;
}

bool healthy() { return g_profile.healthy; }

const std::filesystem::path& profileDirectory() { return g_profile.directory; }

}  // namespace SimStorage
