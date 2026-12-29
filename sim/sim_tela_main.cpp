// sim_tela_main.cpp — TelaOS firmware running in the simulator.
//
// The firmware's own src/main.cpp (Arduino setup()/loop()) runs unmodified. The simulator
// supplies the board (SimDevice), the clock (millis/delay), the flash (data/ → LittleFS),
// and eyes and fingers (virtual panel, SDL window, robot).
//
//   telaos_sim                                               window, mouse = finger
//   telaos_sim --headless --script sim/tests/tela_hello.sim --out shots
//   telaos_sim --headless --extra-data sim/tests/fixtures ...  fixture apps on top of data/
#include "sim_panel.h"
#include "sim_audio.h"
#include "sim_desktop.h"
#include "sim_host_path.h"
#include "sim_robot.h"
#include "sim_preview.h"
#include "sim_tela.h"
#include "sim_window.h"
#include "sim_heap.h"
#include "esp_heap_caps.h"
#include "sim_stack.h"
#include "sim_stack_report.h"
#include "sim_storage.h"

#include "Arduino.h"
#include "core/core.h"
#if __has_include("ui/ui_webview.h")
#include "ui/ui_webview.h"
#endif
#include "hal/display_hal.h"
#include "ui/dom.h"
#include "ui/ui_launcher.h"

#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>

void setup();  // TelaOS src/main.cpp
void loop();
size_t getArduinoLoopTaskStackSize();  // the watch's loop task: Arduino's 8 KB or the firmware's own
extern Core g_core;

namespace {

namespace fs = std::filesystem;

struct Options {
    bool headless = false;
    bool audio = false;
    bool ephemeral = false;
    bool font_smoothing = true;
    bool embedded_icons = true;
    bool board_requested = false;
    int desktop_scale = 0;
    int color_bits = 0;
    int zoom = 1;
    int screen_width = SCREEN_WIDTH;
    int screen_height = SCREEN_HEIGHT;
    long stack_bytes = -1;  // the firmware's stack; -1 = the watch's loop task, 0 = the PC's own
    fs::path out_dir = "shots";
    fs::path data_dir;
    fs::path profile_dir;
    fs::path open_file;
    std::vector<fs::path> extra_data;  // test fixtures flashed on top of data/
    std::vector<fs::path> scripts;
    std::vector<std::string> runs;
};

bool parseScreen(std::string_view value, Options& options) {
    if (value == "board") {
        options.screen_width = SCREEN_WIDTH;
        options.screen_height = SCREEN_HEIGHT;
        return true;
    }
#ifdef TELA_DISPLAY_CONFIGURE_RESOLUTION
    constexpr int maxSide = 8192;  // bound the memory needed for the panel and screenshots
    const auto split = value.find('x');
    if (split == std::string_view::npos)
        return false;
    const char* begin = value.data();
    const char* end = begin + value.size();
    const char* separator = begin + split;
    auto width = std::from_chars(begin, separator, options.screen_width);
    auto height = std::from_chars(separator + 1, end, options.screen_height);
    const bool parsed = width.ec == std::errc{} && width.ptr == separator && height.ec == std::errc{} && height.ptr == end;
    const bool widthValid = options.screen_width > 0 && options.screen_width <= maxSide;
    const bool heightValid = options.screen_height > 0 && options.screen_height <= maxSide;
    return parsed && widthValid && heightValid;
#else
    return false;
#endif
}

bool parseArgs(const std::vector<std::string>& args, Options& o) {
    if (args.empty())
        return false;
    for (size_t i = 1; i < args.size(); ++i) {
        const auto& a = args[i];
        if (a == "--headless") {
            o.headless = true;
            continue;
        }
#ifdef TELA_SIM_AUDIO
        if (a == "--audio") {
            o.audio = true;
            continue;
        }
#endif
        if (a == "--ephemeral") {
            o.ephemeral = true;
            continue;
        }
        if (a == "--no-font-smoothing") {
            o.font_smoothing = false;
            continue;
        }
#ifdef TELA_LAUNCHER_ICON_SOURCE
        if (a == "--no-embedded-icons") {
            o.embedded_icons = false;
            continue;
        }
#endif
        if (i + 1 == args.size())
            return false;
        const auto& v = args[++i];
        if (a == "--script")
            o.scripts.push_back(Sim::hostPath(v));
        else if (a == "--run")
            o.runs.push_back(v);
        else if (a == "--out")
            o.out_dir = Sim::hostPath(v);
        else if (a == "--open" && !v.empty())
            o.open_file = Sim::hostPath(v);
        else if (a == "--desktop-scale") {
            const char* end = v.data() + v.size();
            const auto scale = std::from_chars(v.data(), end, o.desktop_scale);
            const bool valid = o.desktop_scale >= 100 && o.desktop_scale <= 300;
            if (scale.ec != std::errc{} || scale.ptr != end || !valid)
                return false;
        }
        else if (a == "--zoom") {
            const char* end = v.data() + v.size();
            const auto zoom = std::from_chars(v.data(), end, o.zoom);
            if (zoom.ec != std::errc{} || zoom.ptr != end)
                return false;
            o.board_requested = true;
        }
        else if (a == "--color-depth") {
            const bool supports32Bpp = Sim::panelFormat(32, false) == LV_COLOR_FORMAT_XRGB8888;
            if (v == "16") {
                o.color_bits = 16;
            } else if (v == "32" && supports32Bpp) {
                o.color_bits = 32;
            } else {
                std::fprintf(stderr, "[sim] unsupported color depth '%s'\n", v.c_str());
                return false;
            }
        }
        else if (a == "--screen") {
            if (!parseScreen(v, o)) {
                std::fprintf(stderr, "[sim] invalid screen '%s' (expected board or WIDTHxHEIGHT)\n", v.c_str());
                return false;
            }
            o.board_requested = true;
        }
        else if (a == "--data")
            o.data_dir = Sim::hostPath(v);
        else if (a == "--profile" && !v.empty() && !v.starts_with("--"))
            o.profile_dir = Sim::hostPath(v);
        else if (a == "--extra-data")
            o.extra_data.push_back(Sim::hostPath(v));
        else if (a == "--dram-kb" || a == "--psram-kb") {
#ifdef SIM_NATIVE_RUNTIME
            std::fprintf(stderr, "[sim] %s requires the board runtime\n", a.c_str());
            return false;
#else
            // the watch's heaps: sim_heap.cpp reads these before main, the firmware allocates earlier
#endif
        }
        else if (a == "--stack") {
            const auto end = v.data() + v.size();
            const auto result = std::from_chars(v.data(), end, o.stack_bytes);
            const bool validNumber = result.ec == std::errc{} && result.ptr == end;
            if (!validNumber || o.stack_bytes < -1)
                return false;
#ifdef SIM_NATIVE_RUNTIME
            if (o.stack_bytes != 0) {
                std::fprintf(stderr, "[sim] --stack requires the board runtime for a nonzero limit\n");
                return false;
            }
#endif
        }
        else return false;
    }
    return !o.ephemeral || o.profile_dir.empty();
}

}  // namespace

int main(int argc, char** argv) {
    SDL_SetMainReady();
    Options opt;
    if (!parseArgs(Sim::commandLine(argc, argv), opt)) {
        std::printf("TelaOS simulator: --headless | --script <file> | --run \"<cmds>\" | --out <dir> | "
                    "--screen <board|WIDTHxHEIGHT> | --zoom <n> | --data <dir> | --extra-data <dir> | "
#ifdef TELA_SIM_AUDIO
                    "--audio | "
#endif
#ifdef TELA_LAUNCHER_ICON_SOURCE
                    "--no-embedded-icons | "
#endif
                    "--no-font-smoothing | --open <file.bax|file.html|file.htm> | --desktop-scale <percent> | --color-depth <16"
#ifdef TELA_SUPPORT_32BPP
                    "|32"
#endif
                    "> | "
                    "[--profile <dir> | --ephemeral] | "
#ifndef SIM_NATIVE_RUNTIME
                    "--dram-kb <n> | --psram-kb <n> | "
                    "--stack <bytes>"
#else
                    "--stack 0"
#endif
                    "\n");
        return 2;
    }
    SimTela::setFontSmoothing(opt.font_smoothing);
#ifdef TELA_LAUNCHER_ICON_SOURCE
    if (opt.headless)
        UI::Launcher::setEmbeddedIconsEnabled(opt.embedded_icons && opt.desktop_scale == 0);
#endif
    if (opt.headless && opt.desktop_scale) {
        SimTela::setDesktopFontScale(opt.desktop_scale);
        opt.screen_width = opt.screen_width * opt.desktop_scale / 100;
        opt.screen_height = opt.screen_height * opt.desktop_scale / 100;
    }
    const int maxSide = std::max(opt.screen_width, opt.screen_height);
    const bool windowTooLarge = !opt.headless && opt.zoom > std::numeric_limits<int>::max() / maxSide;
    if (windowTooLarge) {
        std::fprintf(stderr, "[sim] zoom makes the window too large\n");
        return 2;
    }
    const auto initialFormat = Sim::panelFormat(opt.headless ? opt.color_bits : 16, opt.headless && opt.desktop_scale);
#ifdef TELA_DISPLAY_CONFIGURE_COLOR
    const bool modeConfigured = display_configure_mode(opt.screen_width, opt.screen_height, initialFormat);
    if (!modeConfigured)
        return 2;
#elif defined(TELA_DISPLAY_CONFIGURE_RESOLUTION)
    const bool resolutionConfigured = display_configure_resolution(opt.screen_width, opt.screen_height);
    if (!resolutionConfigured)
        return 2;
#endif
#if defined(_WIN32) && !defined(SIM_NATIVE_RUNTIME)
    if (opt.stack_bytes != 0) {
        if (const auto monitored = SimStack::monitor())
            std::_Exit(*monitored);
    }
#endif
#ifndef SIM_NATIVE_RUNTIME
    // The firmware's stack: 4/5 of the watch's loop task, for the frames that are larger there
    // (sim_stack.h). A deeper call stops the simulator
    const size_t watch = getArduinoLoopTaskStackSize();
    const long stack = opt.stack_bytes < 0 ? static_cast<long>(watch * 4 / 5) : opt.stack_bytes;
    SimStack::init(static_cast<size_t>(stack), watch);
#endif
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const bool automated = opt.headless || !opt.scripts.empty() || !opt.runs.empty();
    SimTela::initializeClock(automated);

    if (opt.data_dir.empty()) {
        const std::unique_ptr<char, decltype(&SDL_free)> base(SDL_GetBasePath(), SDL_free);
        if (!base) {
            std::fprintf(stderr, "[sim] cannot find executable directory: %s\n", SDL_GetError());
            return 1;
        }
        opt.data_dir = Sim::hostPath(base.get()) / "data";
    }
    const auto assets = Sim::pathUtf8(opt.data_dir);
    std::error_code error;
    const bool assetsMissing = !fs::is_directory(opt.data_dir / "apps", error) || !fs::is_directory(opt.data_dir / "system", error);
    if (assetsMissing) {
        std::fprintf(stderr, "[sim] missing TelaOS resources in %s (expected apps/ and system/)\n", assets.c_str());
        return 1;
    }
    const int files = SimTela::flashData(opt.data_dir);
    if (files <= 0) {
        std::fprintf(stderr, "[sim] cannot load TelaOS resources from %s\n", assets.c_str());
        return 1;
    }
    std::printf("[sim] TelaOS: flashed %d files from %s into LittleFS\n", files, assets.c_str());
    for (const auto& d : opt.extra_data) {
        const int extras = SimTela::flashData(d);
        const auto name = Sim::pathUtf8(d);
        if (extras < 0) {
            std::fprintf(stderr, "[sim] cannot load fixture resources from %s\n", name.c_str());
            return 1;
        }
        std::printf("[sim] TelaOS: + %d fixture files from %s\n", extras, name.c_str());
    }
    const bool useDefaultProfile = opt.profile_dir.empty() && !opt.ephemeral && !automated && opt.extra_data.empty();
    if (useDefaultProfile) {
        opt.profile_dir = Sim::userProfilePath();
        if (opt.profile_dir.empty()) {
            std::fprintf(stderr, "[sim] cannot resolve the user data directory; use --profile <dir>\n");
            return 1;
        }
    }
    if (!opt.profile_dir.empty()) {
        if (!SimStorage::mount(opt.profile_dir))
            return 1;
        std::printf("[sim] user data: %s\n", Sim::pathUtf8(opt.profile_dir).c_str());
    }
    if (automated) {
        fs::create_directories(opt.out_dir, error);
        if (error) {
            std::fprintf(stderr, "[sim] cannot create output directory %s: %s\n",
                         Sim::pathUtf8(opt.out_dir).c_str(), error.message().c_str());
            return 1;
        }
    }

    Sim::Panel panel;
    Sim::PanelConfig pc;
    pc.width = opt.screen_width;
    pc.height = opt.screen_height;
    pc.format = initialFormat;
    panel.init(pc);  // the firmware's display HAL creates the LVGL display on top of it

    Sim::Window window;
    const bool has_window = !opt.headless;
    if (has_window && !window.open(panel, opt.zoom, "TelaOS Sim")) {
        std::fprintf(stderr, "[sim] no window available; use --headless\n");
        return 1;
    }
    Sim::Desktop desktop(window, panel, pc);
#ifdef TELA_SIM_AUDIO
    if (opt.audio) {
        const bool useOutput = automated && opt.profile_dir.empty();
        const auto& directory = useOutput ? opt.out_dir : opt.profile_dir;
        if (!SimAudio::enable(directory))
            return 1;
    }
#endif
    if (has_window)
        desktop.start(!automated && !opt.ephemeral ? opt.profile_dir : fs::path{}, opt.zoom,
                      opt.board_requested || automated, opt.font_smoothing, opt.desktop_scale, opt.color_bits,
                      opt.embedded_icons);

    bool closed = false;
    uint32_t wall_start = SDL_GetTicks();
    // Audio is clocked by SDL even for a headless robot using a dummy device.
    const bool realTime = has_window || opt.audio;
    if (realTime) {
        SimTela::setDelayHook([&window, &closed, &wall_start, has_window](uint32_t) {
            // the window is the simulator's: not the watch's memory, not the watch's stack
            SimStack::onHost([&window, &closed, &wall_start, has_window] {
                SimHeap::Host host;
                if (has_window) {
                    if (!window.pump())
                        closed = true;
                    window.present();
                }
                const uint32_t wall = SDL_GetTicks() - wall_start;
                if (SimTela::now() > wall)
                    SDL_Delay(SimTela::now() - wall);  // pace to the wall clock
            });
        });
    }

    {
        SimHeap::Firmware fw;
        SimStack::run(setup);  // firmware boot: display_init() → SimDevice, launcher
    }
    if (!SimStorage::healthy())
        return 1;
    if (!opt.open_file.empty()) {
        if (has_window) {
            desktop.open(opt.open_file);
        } else {
            std::string message;
            if (!SimPreview::open(opt.open_file, message)) {
                std::fprintf(stderr, "[sim] %s\n", message.c_str());
                return 1;
            }
        }
    }

    // Virtual time moves only through the firmware's own loop(): each pass ends with delay(5).
    const std::function<void()> pass = loop;
    auto advance = [&](uint32_t ms) -> bool {
        const uint32_t target = SimTela::now() + ms;
        while (SimTela::now() < target && !closed && SimStorage::healthy()) {
            if (has_window) {
                const uint32_t before = SDL_GetTicks();
                const bool running = desktop.pumpActions();
                wall_start += SDL_GetTicks() - before;
                if (!running) {
                    closed = true;
                    break;
                }
            }
            SimHeap::Firmware fw;
            SimStack::run(pass);
        }
        return !closed && SimStorage::healthy();
    };

    Sim::RobotHooks hooks;
    hooks.findById = [](const std::string& id) {
#if __has_include("ui/ui_webview.h")
        const auto pos = id.find("::");
        if (pos != id.npos)
            return UI::WebView::find(id.substr(0, pos), id.substr(pos + 2));
#endif
        return g_core.get(id.c_str());
    };
    hooks.stateVar = [](const std::string& var, std::string& value) {
        if (!g_core.store().has(var.c_str())) return false;
        value = g_core.store().getAsString(var.c_str()).c_str();
        return true;
    };
    hooks.console = [](const std::string& line) { Serial.appendInput((line + "\n").c_str()); };
    if (has_window) {
        hooks.keyboard = [&window](bool text, const std::string& input) {
            return window.pushKeyboard(text, input);
        };
        hooks.displayMode = [&window, &desktop](bool enhanced) {
            window.post({enhanced ? Sim::WindowCommand::Desktop : Sim::WindowCommand::Board});
            return desktop.pumpActions() && desktop.desktopMode() == enhanced;
        };
        hooks.pointer = [&window](const std::string& command, int x, int y, float right, float down) {
            window.pushPointer(command, x, y, right, down);
        };
    }
    // Ids the author wrote; generated ones ("_html_3", "_sw1") change from run to run
    hooks.nameOf = [](const lv_obj_t* o) -> std::string {
        DynamicApp& app = g_core.app();
        for (int i = 0; i < app.elementsCount(); ++i) {
            const UI::Element* e = app.elementAt(i);
            if (e && e->obj() == o && !e->id.empty() && e->id.c_str()[0] != '_') return e->id.c_str();
        }
        return {};
    };
#ifdef UI_DOM_WALK  // firmware older than the walk: its trees have no "dom"
    hooks.domNodes = [] {
        std::vector<Sim::DomNode> out;
        std::function<void(UI::Dom::Node, int)> walk = [&](UI::Dom::Node n, int depth) {
            for (; n; n = UI::Dom::nextSibling(n)) {
                Sim::DomNode d;
                d.tag = UI::Dom::tagName(n).c_str();
                for (char& c : d.tag) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                P::String id;
                if (UI::Dom::getAttribute(n, "id", id)) d.id = id.c_str();
                d.obj = UI::Dom::objectOf(n);
                d.depth = depth;
                out.push_back(std::move(d));
                walk(UI::Dom::firstChild(n), depth + 1);
            }
        };
        walk(UI::Dom::firstChild(0), 0);
        return out;
    };
#endif
#ifndef SIM_NATIVE_RUNTIME
    // Use real TLSF allocations, outside the firmware's loop. Never change its counters by hand.
    std::unique_ptr<void, decltype(&SimHeap::capsFree)> heldDram(nullptr, SimHeap::capsFree);
    hooks.dramUntil = [&](const std::string& target) {
        if (target == "release") {
            heldDram.reset();
            return true;
        }
        size_t bytes = 0;
        const auto end = target.data() + target.size();
        const auto parsed = std::from_chars(target.data(), end, bytes);
        const bool invalidSize = parsed.ec != std::errc{} || parsed.ptr != end || !bytes;
        if (invalidSize || heldDram)
            return false;
        const auto free = SimHeap::stats(SimHeap::DRAM).free;
        if (free <= bytes)
            return false;
        heldDram.reset(SimHeap::capsMalloc(free - bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        return heldDram != nullptr;
    };
#endif
    hooks.memJson = [] {
        std::string j = SimHeap::json();  // {"dram": …, "psram": …}
#ifdef SIM_NATIVE_RUNTIME
        j.insert(j.rfind('}'), ", \"runtime\": \"native\"");
#endif
        j.insert(j.rfind('}'), ", \"stack\": " + SimStack::json());
        return j;
    };
    hooks.sleptMs = [] { return SimTela::sleptMs(); };
    hooks.memValue = [](const std::string& figure, double& value) {
        if (figure == "display_lines") {
            value = display_get_buffer_lines();
            return true;
        }
        const size_t cut = figure.find('_');
        if (cut == std::string::npos) return false;
        const std::string heap = figure.substr(0, cut), field = figure.substr(cut + 1);
        if (heap == "stack") {  // the firmware's stack: size, used, free
            const double size = static_cast<double>(SimStack::size());
            const double used = static_cast<double>(SimStack::used());
            if (field == "size")
                value = size;
            else if (field == "used")
                value = used;
            else if (field == "free")
                value = size - used;
            else
                return false;
            return true;
        }
        if (heap != "dram" && heap != "psram") return false;
        const SimHeap::Stats s = SimHeap::stats(heap == "dram" ? SimHeap::DRAM : SimHeap::PSRAM);
        if (field == "free") value = static_cast<double>(s.free);
        else if (field == "min_free") value = static_cast<double>(s.min_free);
        else if (field == "largest") value = static_cast<double>(s.largest_free);
        else if (field == "total") value = static_cast<double>(s.total);
        else if (field == "blocks") value = static_cast<double>(s.blocks);
        else if (field == "failed") value = static_cast<double>(s.failed);
        else return false;
        return true;
    };

    // Boot and preview loading can take longer than the first scripted wait.
    // Start pacing at the first command so HTTP can run between frames.
    if (realTime && automated)
        wall_start = SDL_GetTicks() - SimTela::now();
    Sim::Robot robot(panel, advance, opt.out_dir, hooks);
    bool ok = true;
    for (const auto& s : opt.scripts) {
        if (ok && !robot.quitRequested() && !closed) ok = robot.runFile(s);
    }
    for (const auto& r : opt.runs) {
        if (ok && !robot.quitRequested() && !closed) ok = robot.runText(r);
    }
    SimStack::setScenario("", "");

    if (ok && has_window && !closed && !robot.quitRequested()) {
        while (advance(100)) {
        }
    } else if (!has_window && opt.scripts.empty() && opt.runs.empty()) {
        advance(2000);
        {
            SimHeap::Firmware fw;
            SimStack::run([] { lv_refr_now(nullptr); });
        }
        const auto path = opt.out_dir / "screen.png";
        ok = panel.savePng(path);
        if (!ok)
            std::fprintf(stderr, "[sim] cannot write %s\n", Sim::pathUtf8(path).c_str());
    }

    std::printf("[sim] virtual time %u ms, %u frames, %u flushes\n", SimTela::now(), panel.frames(),
                panel.flushes());
#ifdef SIM_NATIVE_RUNTIME
    std::printf("[sim] native runtime: host stack and allocator\n");
#else
    for (const SimHeap::Region r : {SimHeap::DRAM, SimHeap::PSRAM}) {
        const SimHeap::Stats s = SimHeap::stats(r);
        std::printf("[sim] %s: free %zu of %zu, lowest %zu, largest block %zu, %zu blocks, %zu failed\n",
                    r == SimHeap::DRAM ? "DRAM" : "PSRAM", s.free, s.total, s.min_free, s.largest_free, s.blocks,
                    s.failed);
    }
    if (SimStack::size())
        std::printf("[sim] stack: used %zu of %zu bytes (the watch's loop task has %zu)\n", SimStack::used(),
                    SimStack::size(), SimStack::watch());
#endif
    std::printf("[sim] robot: %d passed, %d failed\n", robot.passed(), robot.failed());
    // Deleting animated labels can still read their fonts. Retire the screen
    // before static destruction can release the TTF data borrowed by LVGL.
    SimStack::run([] {
        SimHeap::Firmware firmware;
        if (auto* screen = lv_screen_active())
            lv_obj_clean(screen);
    });
    if (realTime)
        SimTela::setDelayHook({});
#ifdef TELA_SIM_AUDIO
    SimAudio::shutdown();
#endif
    if (has_window)
        window.close();
    return (ok && robot.failed() == 0 && SimStorage::healthy()) ? 0 : 1;
}
