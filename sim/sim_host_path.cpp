#include "sim_host_path.h"

#include <fcntl.h>
#include <memory>

#ifdef _WIN32
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#else
#include <SDL.h>
#include <unistd.h>
#endif

namespace Sim {

std::FILE* createExclusive(const std::filesystem::path& path) {
#ifdef _WIN32
    const int fd = _wopen(path.c_str(), _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    const int fd = open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
#endif
    if (fd < 0)
        return nullptr;
    std::FILE* out = fdopen(fd, "wb");
    if (!out)
        close(fd);
    return out;
}

std::vector<std::string> commandLine(int argc, char** argv) {
#ifdef _WIN32
    // Keep the normal CRT entry point for the heap options read before main.
    // Use the wide command line here to preserve both paths and Lua/robot text.
    std::unique_ptr<wchar_t*, decltype(&LocalFree)> wide(
        CommandLineToArgvW(GetCommandLineW(), &argc), LocalFree);
    if (!wide)
        return {};
    std::vector<std::string> args;
    args.reserve(argc);
    for (int i = 0; i < argc; ++i) {
        const auto utf8 = std::filesystem::path(wide.get()[i]).u8string();
        args.emplace_back(utf8.begin(), utf8.end());
    }
    return args;
#else
    return {argv, argv + argc};
#endif
}

std::filesystem::path userProfilePath() {
#ifdef _WIN32
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE)
        return {};
    PWSTR directory = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &directory);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> base(directory, CoTaskMemFree);
    if (SUCCEEDED(com))
        CoUninitialize();
    if (FAILED(result) || !base)
        return {};
    return std::filesystem::path(base.get()) / "TelaOS";
#else
    const std::unique_ptr<char, decltype(&SDL_free)> base(SDL_GetPrefPath("OpenTela", "TelaOS"), SDL_free);
    return base ? hostPath(base.get()) : std::filesystem::path{};
#endif
}

bool openHostDirectory(const std::filesystem::path& directory) {
    std::error_code ec;
    const auto path = std::filesystem::absolute(directory, ec);
    if (ec || !std::filesystem::is_directory(path, ec))
        return false;
#ifdef _WIN32
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE)
        return false;
    const auto result = ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (SUCCEEDED(com))
        CoUninitialize();
    return reinterpret_cast<INT_PTR>(result) > 32;
#else
    constexpr char hex[] = "0123456789ABCDEF";
    std::string uri = "file://";
    for (unsigned char ch : pathUtf8(path)) {
        const bool letter = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
        const bool digit = ch >= '0' && ch <= '9';
        const bool unreserved = ch == '/' || ch == '-' || ch == '_' || ch == '.' || ch == '~';
        if (letter || digit || unreserved) {
            uri += static_cast<char>(ch);
        } else {
            uri += '%';
            uri += hex[ch >> 4];
            uri += hex[ch & 0x0F];
        }
    }
    return SDL_OpenURL(uri.c_str()) == 0;
#endif
}

}  // namespace Sim
