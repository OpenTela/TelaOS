#include "sim_fs_viewer.h"

#include "LittleFS.h"
#include "sim_flash_layout.h"
#include "sim_host_path.h"
#include "sim_sdl_text.h"
#include "sim_storage.h"

#include <algorithm>
#include <cctype>
#include <iomanip>
#include <initializer_list>
#include <locale>
#include <sstream>
#include <string_view>

namespace Sim {
namespace {

constexpr int rowTop = 72;
constexpr int rowHeight = 28;
constexpr int margin = 12;
constexpr SDL_Rect upButton{12, 12, 32, 32};
constexpr SDL_Rect refreshButton{52, 12, 32, 32};
constexpr char upIcon[] = "\uE5D8";       // arrow_upward
constexpr char refreshIcon[] = "\uE5D5";  // refresh
constexpr SDL_Color ink{36, 48, 65, 255};
constexpr SDL_Color muted{88, 102, 121, 255};
constexpr SDL_Color blue{40, 100, 177, 255};
constexpr SDL_Color background{243, 246, 251, 255};
constexpr SDL_Color button{228, 235, 246, 255};
constexpr SDL_Color divider{213, 221, 233, 255};

struct Icon {
    const char* text;
    SDL_Color color;
};

Icon iconFor(const std::string& name, bool folder) {
    if (folder)
        return {"\uE2C7", {161, 98, 18, 255}};  // folder

    const auto dot = name.find_last_of('.');
    std::string ext = dot == std::string::npos ? std::string{} : name.substr(dot);
    for (auto& ch : ext)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));

    const std::string_view extension = ext;
    const auto isAny = [extension](std::initializer_list<std::string_view> formats) {
        return std::find(formats.begin(), formats.end(), extension) != formats.end();
    };
    if (extension == ".bax")
        return {"\uE5C3", blue};  // apps
    const bool isImage = isAny({".png", ".jpg", ".jpeg", ".gif", ".bmp", ".svg", ".webp"});
    if (isImage)
        return {"\uE3F4", {125, 68, 157, 255}};  // image
    if (isAny({".css", ".html", ".js", ".lua", ".xml"}))
        return {"\uE87B", {15, 119, 106, 255}};  // extension
    if (isAny({".json", ".ini", ".cfg", ".yaml", ".yml", ".toml"}))
        return {"\uE8B8", {126, 87, 30, 255}};  // settings
    if (isAny({".txt", ".md", ".csv", ".log"}))
        return {"\uE873", blue};  // description
    return {"\uE226", muted};  // attach_file
}

void fill(SDL_Renderer* renderer, const SDL_Rect& box, SDL_Color color) {
    SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, 255);
    SDL_RenderFillRect(renderer, &box);
}

std::string parentOf(const std::string& folder) {
    return folder.substr(0, std::max<size_t>(1, folder.rfind('/')));
}

std::string decimalLabel(double value, int precision) {
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::fixed << std::setprecision(precision) << value;
    auto label = stream.str();
    std::replace(label.begin(), label.end(), '.', ',');
    return label;
}

std::string bytesLabel(uintmax_t size) {
    constexpr uintmax_t kilobyte = 1024;
    constexpr uintmax_t megabyte = 1024 * kilobyte;
    if (size < kilobyte)
        return std::to_string(size) + " Б";
    const auto unit = size >= megabyte ? megabyte : kilobyte;
    const auto label = decimalLabel(static_cast<double>(size) / unit, size % unit == 0 ? 0 : 2);
    return label + (unit == megabyte ? " МБ" : " КБ");
}

std::string usageLabel(uintmax_t bytes, uintmax_t capacity) {
    const auto percent = decimalLabel(100.0 * bytes / capacity, 1);
    return bytesLabel(bytes) + " (" + percent + " %)";
}

bool createToolWindow(SDL_Window* owner, const char* title, int width, int height,
                      SDL_Window*& window, SDL_Renderer*& renderer) {
    if (window)
        return true;
    const int display = SDL_GetWindowDisplayIndex(owner);
    const int centered = SDL_WINDOWPOS_CENTERED_DISPLAY(std::max(0, display));
    window = SDL_CreateWindow(title, centered, centered, width, height, SDL_WINDOW_RESIZABLE);
    if (!window)
        return false;
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) {
        SDL_DestroyWindow(window);
        window = nullptr;
        return false;
    }
    SDL_SetWindowMinimumSize(window, 400, 280);
    return true;
}

std::filesystem::path profilePath() {
    const auto& path = SimStorage::profileDirectory();
    if (path.empty())
        return {};
    std::error_code ec;
    auto absolute = std::filesystem::absolute(path, ec);
    if (ec)
        absolute = path;
    return absolute.make_preferred();
}

constexpr int partitionTop = 168;
constexpr int partitionRowHeight = 28;
constexpr int partitionSlots = std::max(1, static_cast<int>(flashLayout.size()));
constexpr int profileTop = partitionTop + partitionSlots * partitionRowHeight + 20;
constexpr int statsHeight = profileTop + 72;

struct ProfileButtons {
    SDL_Rect open;
    SDL_Rect copy;
};

ProfileButtons profileButtons(int width) {
    const int copyX = width - margin - 144;
    return {{copyX - 148, profileTop, 140, 32}, {copyX, profileTop, 144, 32}};
}

std::string partitionPurpose(const FlashPartition& partition) {
    if (partition.name == "storage")
        return "LittleFS";
    if (partition.subtype == "nvs")
        return "Настройки (NVS)";
    if (partition.subtype == "ota")
        return "Состояние OTA";
    if (partition.subtype.starts_with("ota_"))
        return "Прошивка · OTA " + std::string(partition.subtype.substr(4));
    return std::string(partition.subtype);
}

}  // namespace

bool FsViewer::open(SDL_Window* owner) {
    const auto title = "LittleFS " + folder_;
    const bool windowCreated = createToolWindow(owner, title.c_str(), 620, 438, window_, renderer_);
    if (!windowCreated)
        return false;
    owner_ = owner;
    load();
    SDL_RaiseWindow(window_);
    draw();
    return true;
}

void FsViewer::close() {
    if (renderer_)
        SDL_DestroyRenderer(renderer_);
    if (window_)
        SDL_DestroyWindow(window_);
    window_ = nullptr;
    owner_ = nullptr;
    renderer_ = nullptr;
}

void FsViewer::dismiss() {
    auto* owner = owner_;
    close();
    SDL_RaiseWindow(owner);
}

void FsViewer::load() {
    while (folder_ != "/" && LittleFS.dirs.count(folder_) == 0)
        folder_ = parentOf(folder_);
    entries_.clear();
    for (const auto& path : LittleFS.listDir(folder_.c_str())) {
        const auto file = LittleFS.files.find(path);
        const bool folder = LittleFS.dirs.count(path) != 0;
        const auto name = path.substr(path.rfind('/') + 1);
        if (folder)
            entries_.push_back({name, 0, Entry::Kind::Folder});
        else if (file != LittleFS.files.end())
            entries_.push_back({name, file->second.size(), Entry::Kind::File});
    }
    std::sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) {
        return a.kind != b.kind ? a.kind == Entry::Kind::Folder : a.name < b.name;
    });
    if (folder_ != "/")
        entries_.insert(entries_.begin(), {"..", 0, Entry::Kind::Parent});
    selected_ = first_ = 0;
    SDL_SetWindowTitle(window_, ("LittleFS " + folder_).c_str());
}

void FsViewer::up() {
    if (folder_ != "/") {
        const auto name = folder_.substr(folder_.rfind('/') + 1);
        folder_ = parentOf(folder_);
        load();
        const auto previous = std::find_if(entries_.begin(), entries_.end(), [&name](const Entry& entry) {
            return entry.kind == Entry::Kind::Folder && entry.name == name;
        });
        if (previous != entries_.end())
            moveSelection(static_cast<int>(previous - entries_.begin()));
    }
}

void FsViewer::enter() {
    if (entries_.empty())
        return;
    const auto& entry = entries_[selected_];
    if (entry.kind == Entry::Kind::Parent) {
        up();
        return;
    }
    if (entry.kind == Entry::Kind::File)
        return;
    if (folder_ != "/")
        folder_ += '/';
    folder_ += entry.name;
    load();
}

int FsViewer::rowsVisible() const {
    int height = 0;
    SDL_GetWindowSize(window_, nullptr, &height);
    return std::max(1, (height - rowTop) / rowHeight);
}

void FsViewer::moveSelection(int row) {
    const int last = std::max(0, static_cast<int>(entries_.size()) - 1);
    selected_ = std::clamp(row, 0, last);
    first_ = std::clamp(first_, std::max(0, selected_ - rowsVisible() + 1), selected_);
}

bool FsViewer::handle(const SDL_Event& event) {
    if (!window_)
        return false;
    const auto id = SDL_GetWindowID(window_);
    switch (event.type) {
        case SDL_WINDOWEVENT:
            if (event.window.windowID != id)
                return false;
            if (event.window.event == SDL_WINDOWEVENT_CLOSE) {
                dismiss();
            } else {
                const bool changed = event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED;
                if (changed || event.window.event == SDL_WINDOWEVENT_EXPOSED)
                    draw();
            }
            return true;
        case SDL_KEYDOWN:
            if (event.key.windowID != id)
                return false;
            switch (event.key.keysym.sym) {
                case SDLK_ESCAPE: dismiss(); return true;
                case SDLK_BACKSPACE: up(); break;
                case SDLK_F5: load(); break;
                case SDLK_KP_ENTER:
                case SDLK_RETURN: enter(); break;
                case SDLK_UP: moveSelection(selected_ - 1); break;
                case SDLK_DOWN: moveSelection(selected_ + 1); break;
                case SDLK_PAGEUP: moveSelection(selected_ - rowsVisible()); break;
                case SDLK_PAGEDOWN: moveSelection(selected_ + rowsVisible()); break;
                default: return true;
            }
            break;
        case SDL_MOUSEBUTTONDOWN: {
            if (event.button.windowID != id)
                return false;
            if (event.button.button != SDL_BUTTON_LEFT)
                return true;
            const SDL_Point point{event.button.x, event.button.y};
            const int row = first_ + (point.y - rowTop) / rowHeight;
            if (SDL_PointInRect(&point, &upButton)) {
                up();
            } else if (SDL_PointInRect(&point, &refreshButton)) {
                load();
            } else {
                const bool onRow = point.y >= rowTop && row < first_ + rowsVisible();
                if (onRow && row < static_cast<int>(entries_.size())) {
                    selected_ = row;
                    if (event.button.clicks >= 2)
                        enter();
                }
            }
            break;
        }
        case SDL_MOUSEWHEEL:
            if (event.wheel.windowID != id)
                return false;
            first_ -= std::clamp(event.wheel.y, -32, 32) * 3;
            break;
        case SDL_MOUSEBUTTONUP:
            return event.button.windowID == id;
        case SDL_MOUSEMOTION:
            return event.motion.windowID == id;
        case SDL_DROPFILE:
            if (event.drop.windowID != id)
                return false;
            SDL_free(event.drop.file);
            return true;
        default:
            return false;
    }
    draw();
    return true;
}

void FsViewer::draw() {
    int width = 0;
    SDL_GetWindowSize(window_, &width, nullptr);
    const int count = static_cast<int>(entries_.size());
    const int capacity = rowsVisible();
    first_ = std::clamp(first_, 0, std::max(0, count - capacity));
    const int sizeColumn = width - 122;

    SDL_SetRenderDrawColor(renderer_, 255, 255, 255, 255);
    SDL_RenderClear(renderer_);
    fill(renderer_, {0, 0, width, rowTop}, background);
    fill(renderer_, {0, rowTop - 1, width, 1}, divider);
    fill(renderer_, upButton, folder_ == "/" ? background : button);
    fill(renderer_, refreshButton, button);
    drawHostText(renderer_, upIcon, upButton.x + 8, 34, upButton.x + upButton.w, folder_ == "/" ? muted : ink);
    drawHostText(renderer_, refreshIcon, refreshButton.x + 8, 34, refreshButton.x + refreshButton.w, ink);
    drawHostText(renderer_, folder_, 100, 34, width - margin, ink);
    drawHostText(renderer_, "Имя", margin, 63, sizeColumn, muted);
    drawHostText(renderer_, "Размер", sizeColumn, 63, width - margin, muted);

    const int parentRows = folder_ == "/" ? 0 : 1;
    if (count == parentRows)
        drawHostText(renderer_, "Папка пуста", 38, rowTop + parentRows * rowHeight + 20, width - margin, muted);
    for (int i = first_; i < std::min(count, first_ + capacity); ++i) {
        const int y = rowTop + (i - first_) * rowHeight;
        if (i == selected_)
            fill(renderer_, {0, y, width, rowHeight}, {222, 235, 253, 255});
        const auto& entry = entries_[i];
        const auto icon = entry.kind == Entry::Kind::Parent ? Icon{upIcon, muted}
            : iconFor(entry.name, entry.kind == Entry::Kind::Folder);
        drawHostText(renderer_, icon.text, margin, y + 20, 32, icon.color);
        drawHostText(renderer_, entry.name, 38, y + 20, sizeColumn - 10, ink);
        if (entry.kind == Entry::Kind::File)
            drawHostText(renderer_, bytesLabel(entry.size), sizeColumn, y + 20, width - margin, muted);
    }
    if (count > capacity) {
        const int track = capacity * rowHeight;
        const int thumb = std::max(18, track * capacity / count);
        const int offset = (track - thumb) * first_ / (count - capacity);
        fill(renderer_, {width - 6, rowTop + offset, 4, thumb}, {154, 172, 197, 255});
    }
    SDL_RenderPresent(renderer_);
}

bool FsStatsWindow::open(SDL_Window* owner) {
    const bool windowCreated = createToolWindow(owner, "Статистика LittleFS", 640, 432, window_, renderer_);
    if (!windowCreated)
        return false;
    owner_ = owner;
    SDL_RaiseWindow(window_);
    draw();
    return true;
}

void FsStatsWindow::close() {
    if (renderer_)
        SDL_DestroyRenderer(renderer_);
    if (window_)
        SDL_DestroyWindow(window_);
    window_ = nullptr;
    owner_ = nullptr;
    renderer_ = nullptr;
    scroll_ = 0;
}

void FsStatsWindow::dismiss() {
    auto* owner = owner_;
    close();
    SDL_RaiseWindow(owner);
}

void FsStatsWindow::copyProfilePath() const {
    const auto path = profilePath().u8string();
    if (!path.empty())
        SDL_SetClipboardText(reinterpret_cast<const char*>(path.c_str()));
}

void FsStatsWindow::openProfileDirectory() const {
    const auto path = profilePath();
    if (!path.empty() && !openHostDirectory(path))
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Профиль TelaOS", "Не удалось открыть папку профиля.", window_);
}

bool FsStatsWindow::handle(const SDL_Event& event) {
    if (!window_)
        return false;
    const auto id = SDL_GetWindowID(window_);
    switch (event.type) {
        case SDL_WINDOWEVENT: {
            if (event.window.windowID != id)
                return false;
            if (event.window.event == SDL_WINDOWEVENT_CLOSE) {
                dismiss();
                return true;
            }
            const bool redraw = event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                                event.window.event == SDL_WINDOWEVENT_EXPOSED;
            if (!redraw)
                return true;
            break;
        }
        case SDL_KEYDOWN:
            if (event.key.windowID != id)
                return false;
            switch (event.key.keysym.sym) {
                case SDLK_ESCAPE: dismiss(); return true;
                case SDLK_UP: scroll_ -= partitionRowHeight; break;
                case SDLK_DOWN: scroll_ += partitionRowHeight; break;
                case SDLK_F5: break;
                case SDLK_c:
                    if (event.key.keysym.mod & KMOD_CTRL)
                        copyProfilePath();
                    return true;
                default: return true;
            }
            break;
        case SDL_MOUSEWHEEL:
            if (event.wheel.windowID != id)
                return false;
            scroll_ -= std::clamp(event.wheel.y, -32, 32) * partitionRowHeight;
            break;
        case SDL_MOUSEBUTTONDOWN: {
            if (event.button.windowID != id)
                return false;
            if (event.button.button != SDL_BUTTON_LEFT)
                return true;
            int width = 0;
            SDL_GetWindowSize(window_, &width, nullptr);
            const auto buttons = profileButtons(width);
            const SDL_Point point{event.button.x, event.button.y + scroll_};
            if (SDL_PointInRect(&point, &buttons.open))
                openProfileDirectory();
            else if (SDL_PointInRect(&point, &buttons.copy))
                copyProfilePath();
            return true;
        }
        default:
            return false;
    }
    draw();
    return true;
}

void FsStatsWindow::draw() {
    int width = 0, height = 0;
    SDL_GetWindowSize(window_, &width, &height);
    scroll_ = std::clamp(scroll_, 0, std::max(0, statsHeight - height));
    const auto text = [this](const std::string& value, int x, int baseline, int right, SDL_Color color) {
        drawHostText(renderer_, value, x, baseline - scroll_, right, color);
    };
    const auto right = width - margin;
    const auto mid = width / 2;
    const uintmax_t used = LittleFS.usedBytes();
    const auto storage = std::find_if(flashLayout.begin(), flashLayout.end(), [](const auto& partition) {
        return partition.name == "storage";
    });
    const auto capacity = storage == flashLayout.end() ? 0 : storage->bytes;
    const auto available = capacity > used ? capacity - used : 0;

    SDL_SetRenderDrawColor(renderer_, 255, 255, 255, 255);
    SDL_RenderClear(renderer_);
    fill(renderer_, {0, -scroll_, width, 134}, background);
    text("LittleFS", margin, 28, mid, ink);
    text("Занято файлами", margin, 55, mid, muted);
    text(capacity ? usageLabel(used, capacity) : bytesLabel(used), margin, 77, mid, ink);
    if (capacity) {
        text("Всего " + bytesLabel(capacity), mid, 28, right, ink);
        text("Свободно (оценка)", mid, 55, right, muted);
        text(usageLabel(available, capacity), mid, 77, right, ink);
        const auto barWidth = width - 2 * margin;
        const auto filled = static_cast<int>(barWidth * (static_cast<double>(std::min(used, capacity)) / capacity));
        fill(renderer_, {margin, 89 - scroll_, barWidth, 8}, button);
        fill(renderer_, {margin, 89 - scroll_, filled, 8}, blue);
    }
    const auto folders = LittleFS.dirs.size() - LittleFS.dirs.count("/");
    text("Файлов " + std::to_string(LittleFS.files.size()) + "   Папок " + std::to_string(folders),
         margin, 119, right, muted);

    text("Разметка флеша", margin, 156, right, ink);
    if (flashLayout.empty())
        text("Схема недоступна", margin, partitionTop + 20, right, muted);
    const auto sizeColumn = width - 108;
    int y = partitionTop;
    for (const auto& partition : flashLayout) {
        fill(renderer_, {margin, y - scroll_, right - margin, 1}, divider);
        text(std::string(partition.name), margin, y + 20, 118, ink);
        text(partitionPurpose(partition), 124, y + 20, sizeColumn, muted);
        text(bytesLabel(partition.bytes), sizeColumn, y + 20, right, ink);
        y += partitionRowHeight;
    }

    const auto path = profilePath().u8string();
    text("Профиль", margin, profileTop + 22, mid, ink);
    if (!path.empty()) {
        auto buttons = profileButtons(width);
        buttons.open.y -= scroll_;
        buttons.copy.y -= scroll_;
        fill(renderer_, buttons.open, button);
        fill(renderer_, buttons.copy, button);
        text("Открыть папку", buttons.open.x + 10, profileTop + 22, buttons.copy.x - 8, ink);
        text("Копировать путь", buttons.copy.x + 10, profileTop + 22, right, ink);
    }
    text(path.empty() ? "Временный" : std::string(path.begin(), path.end()), margin, profileTop + 53, right, muted);
    SDL_RenderPresent(renderer_);
}

}  // namespace Sim
