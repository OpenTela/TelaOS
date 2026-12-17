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
#include "sim_robot.h"
#include "sim_tela.h"
#include "sim_window.h"
#include "sim_heap.h"
#include "sim_stack.h"
#include "sim_stack_report.h"

#include "Arduino.h"
#include "core/core.h"
#include "ui/dom.h"
#include "../src/utils/timezone.h"  // also when TELAOS_DIR points to the PR base

#include <SDL.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

void setup();  // TelaOS src/main.cpp
void loop();
size_t getArduinoLoopTaskStackSize();  // the watch's loop task: Arduino's 8 KB or the firmware's own
extern Core g_core;

namespace {

struct Options {
    bool headless = false;
    int zoom = 1;
    long stack_bytes = -1;  // the firmware's stack; -1 = the watch's loop task, 0 = the PC's own
    std::string out_dir = "shots";
    std::string data_dir = TELAOS_DATA_DIR;
    std::vector<std::string> extra_data;  // test fixtures flashed on top of data/
    std::vector<std::string> scripts;
    std::vector<std::string> runs;
};

bool parseArgs(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const char* v = (i + 1 < argc) ? argv[i + 1] : nullptr;
        if (a == "--headless") {
            o.headless = true;
            continue;
        }
        if (!v) return false;
        ++i;
        if (a == "--script") o.scripts.push_back(v);
        else if (a == "--run") o.runs.push_back(v);
        else if (a == "--out") o.out_dir = v;
        else if (a == "--zoom") o.zoom = std::atoi(v);
        else if (a == "--data") o.data_dir = v;
        else if (a == "--extra-data") o.extra_data.push_back(v);
        else if (a == "--dram-kb" || a == "--psram-kb") {
            // the watch's heaps: sim_heap.cpp reads these before main, the firmware allocates earlier
        }
        else if (a == "--stack")
            o.stack_bytes = std::strtol(v, nullptr, 10);
        else return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    SDL_SetMainReady();
    Options opt;
    if (!parseArgs(argc, argv, opt)) {
        std::printf("TelaOS simulator: --headless | --script <file> | --run \"<cmds>\" | --out <dir> | "
                    "--zoom <n> | --data <dir> | --extra-data <dir> | --dram-kb <n> | --psram-kb <n> | "
                    "--stack <bytes>\n");
        return 2;
    }
#if defined(_WIN32) && !defined(SIM_ASAN)
    if (opt.stack_bytes != 0) {
        if (const auto monitored = SimStack::monitor())
            std::_Exit(*monitored);
    }
#endif
#ifndef SIM_ASAN  // ASan's frames are its own, larger: the firmware stays on the PC's stack there
    // The firmware's stack: 4/5 of the watch's loop task, for the frames that are larger there
    // (sim_stack.h). A deeper call stops the simulator
    const size_t watch = getArduinoLoopTaskStackSize();
    const long stack = opt.stack_bytes < 0 ? static_cast<long>(watch * 4 / 5) : opt.stack_bytes;
    SimStack::init(static_cast<size_t>(stack), watch);
#endif
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    setLocalTimezone("UTC0");  // like the watch before its first BLE time sync

    Sim::Panel panel;
    Sim::PanelConfig pc;
    pc.width = SCREEN_WIDTH;
    pc.height = SCREEN_HEIGHT;
    panel.init(pc);  // the firmware's display HAL creates the LVGL display on top of it

    Sim::Window window;
    const bool has_window = !opt.headless;
    if (has_window && !window.open(panel, opt.zoom, "TelaOS Sim")) {
        std::fprintf(stderr, "[sim] no window available; use --headless\n");
        return 1;
    }

    const int files = SimTela::flashData(opt.data_dir);
    std::printf("[sim] TelaOS: flashed %d files from %s into LittleFS\n", files, opt.data_dir.c_str());
    for (const auto& d : opt.extra_data) {
        std::printf("[sim] TelaOS: + %d fixture files from %s\n", SimTela::flashData(d), d.c_str());
    }

    bool closed = false;
    if (has_window) {
        const uint32_t wall_start = SDL_GetTicks();
        // wall_start by value: the hook outlives this block
        SimTela::setDelayHook([&window, &closed, wall_start](uint32_t) {
            // the window is the simulator's: not the watch's memory, not the watch's stack
            SimStack::onHost([&window, &closed, wall_start] {
                SimHeap::Host host;
                if (!window.pump())
                    closed = true;
                window.present();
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

    // Virtual time moves only through the firmware's own loop(): each pass ends with delay(5).
    const std::function<void()> pass = loop;
    auto advance = [&](uint32_t ms) -> bool {
        const uint32_t target = SimTela::now() + ms;
        while (SimTela::now() < target && !closed) {
            SimHeap::Firmware fw;
            SimStack::run(pass);
        }
        return !closed;
    };

    Sim::RobotHooks hooks;
    hooks.findById = [](const std::string& id) { return g_core.get(id.c_str()); };
    hooks.stateVar = [](const std::string& var, std::string& value) {
        if (!g_core.store().has(var.c_str())) return false;
        value = g_core.store().getAsString(var.c_str()).c_str();
        return true;
    };
    hooks.console = [](const std::string& line) { Serial.appendInput((line + "\n").c_str()); };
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
    hooks.memJson = [] {
        std::string j = SimHeap::json();  // {"dram": …, "psram": …}
        j.insert(j.rfind('}'), ", \"stack\": " + SimStack::json());
        return j;
    };
    hooks.sleptMs = [] { return SimTela::sleptMs(); };
    hooks.memValue = [](const std::string& figure, double& value) {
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

    Sim::Robot robot(panel, advance, opt.out_dir, hooks);
    bool ok = true;
    for (const auto& s : opt.scripts) {
        if (ok && !robot.quitRequested() && !closed) ok = robot.runFile(s);
    }
    for (const auto& r : opt.runs) {
        if (ok && !robot.quitRequested() && !closed) ok = robot.runText(r);
    }
    SimStack::setScenario("", "");

    if (has_window && !closed && !robot.quitRequested()) {
        while (advance(100)) {
        }
    } else if (!has_window && opt.scripts.empty() && opt.runs.empty()) {
        advance(2000);
        {
            SimHeap::Firmware fw;
            SimStack::run([] { lv_refr_now(nullptr); });
        }
        panel.savePng(opt.out_dir + "/screen.png");
    }

    std::printf("[sim] virtual time %u ms, %u frames, %u flushes\n", SimTela::now(), panel.frames(),
                panel.flushes());
    for (const SimHeap::Region r : {SimHeap::DRAM, SimHeap::PSRAM}) {
        const SimHeap::Stats s = SimHeap::stats(r);
        std::printf("[sim] %s: free %zu of %zu, lowest %zu, largest block %zu, %zu blocks, %zu failed\n",
                    r == SimHeap::DRAM ? "DRAM" : "PSRAM", s.free, s.total, s.min_free, s.largest_free, s.blocks,
                    s.failed);
    }
    if (SimStack::size())
        std::printf("[sim] stack: used %zu of %zu bytes (the watch's loop task has %zu)\n", SimStack::used(),
                    SimStack::size(), SimStack::watch());
    std::printf("[sim] robot: %d passed, %d failed\n", robot.passed(), robot.failed());
    if (has_window) window.close();
    return (ok && robot.failed() == 0) ? 0 : 1;
}
