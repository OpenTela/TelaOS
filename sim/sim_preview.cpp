#include "sim_preview.h"

#include "sim_heap.h"
#include "sim_host_path.h"
#include "sim_stack.h"

#include "core/app_manager.h"
#include "LittleFS.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <set>
#include <vector>

namespace {

namespace fs = std::filesystem;
constexpr std::string_view previewDir = "/.telaos-preview";
constexpr std::string_view baxFile = "/.telaos-preview/preview.bax";
constexpr std::string_view htmlFile = "/.telaos-preview/preview.html";
fs::path resourceRoot;
bool htmlPreview = false;
std::set<std::string> loadedAssets;

bool readFile(const fs::path& file, std::vector<uint8_t>& bytes) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec))
        return false;
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return false;
    in.exceptions(std::ios::badbit);
    try {
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    } catch (const std::ios_base::failure&) {
        return false;
    }
    return true;
}

void readAsset(const std::string& path) {
    const bool outsidePreview = !SimPreview::isPath(path) || path.size() <= previewDir.size();
    if (outsidePreview)
        return;
    SimStack::onHost([&path] {
        SimHeap::Host host;
        if (!loadedAssets.insert(path).second)
            return;
        const auto relative = Sim::hostPath(std::string_view(path).substr(previewDir.size() + 1));
        if (relative.has_root_path())
            return;
        std::error_code ec;
        auto source = fs::canonical(resourceRoot / relative, ec);
        // The firmware resolves stylesheet names under resources/. Standalone BAX projects
        // can also keep those files beside the document.
        const bool missingResource = ec && relative.begin() != relative.end() && *relative.begin() == "resources";
        if (missingResource && !htmlPreview)
            source = fs::canonical(resourceRoot / relative.lexically_relative("resources"), ec);
        const auto inside = source.lexically_relative(resourceRoot);
        if (ec || inside.empty() || *inside.begin() == "..")
            return;
        std::vector<uint8_t> bytes;
        if (readFile(source, bytes))
            LittleFS.files.emplace(path, std::move(bytes));
    });
}

}  // namespace

namespace SimPreview {

bool isPath(std::string_view path) {
    return path == previewDir || (path.starts_with(previewDir) && path[previewDir.size()] == '/');
}

bool open(const fs::path& path, std::string& error) {
#ifdef TELA_APP_PREVIEW
    auto ext = Sim::pathUtf8(path.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) { return std::tolower(ch); });
    std::error_code ec;
    const auto source = fs::canonical(path, ec);
    std::vector<uint8_t> data;
    const bool html = ext == ".html" || ext == ".htm";
#ifndef TELA_HTML_DOCUMENT
    // The simulator can also be built against an older firmware checkout.
    if (html) {
        error = "This firmware checkout does not support HTML documents";
        return false;
    }
#endif
    const bool supported = ext == ".bax" || html;
    if (!supported || ec || !readFile(source, data) || data.empty()) {
        error = "Cannot read BAX or HTML file: " + Sim::pathUtf8(path);
        return false;
    }
    const auto previewFile = html ? htmlFile : baxFile;

    // Close the previous preview before dropping copies used by its scripts and image cache.
    SimStack::run([] {
        SimHeap::Firmware firmware;
        auto& app = App::Manager::instance();
        if (isPath(app.currentApp().c_str())) {
            app.returnToLauncher();
            app.processPendingLaunch();
        }
    });
    std::erase_if(LittleFS.files, [](const auto& entry) { return isPath(entry.first); });
    std::erase_if(LittleFS.dirs, [](const auto& entry) { return isPath(entry); });
    resourceRoot = source.parent_path();
    htmlPreview = html;
    loadedAssets.clear();
    LittleFS.dirs.emplace(previewDir);
    LittleFS.files.emplace(std::string(previewFile), std::move(data));
    LittleFS.setReadHook(readAsset);

    bool launched = false;
    SimStack::run([&launched, previewFile] {
        SimHeap::Firmware firmware;
#ifdef TELA_HTML_DOCUMENT
        launched = App::Manager::instance().launchPreview(previewFile.data(), htmlPreview);
#else
        launched = App::Manager::instance().launchPreview(previewFile.data());
#endif
    });
    if (launched)
        return true;
    error = "Cannot open file: " + Sim::pathUtf8(path);
#else
    (void)path;
    error = "This firmware checkout does not support opening BAX files";
#endif
    return false;
}

}  // namespace SimPreview
