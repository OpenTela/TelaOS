// sim_robot.h — scripted "robot finger": taps, drags, screenshots and checks.
//
// Script: one command per line (or ';'-separated), '#' starts a comment.
// Targets are one token:
//   @id            widget by id (TelaOS element id; lv_obj_set_name on LVGL 9.3+)
//   @id:fx,fy      point inside the widget box, fractions 0..1 (e.g. @slider:0.9,0.5)
//   "text"         visible label / span paragraph / button-matrix key / dropdown or roller line
//   x,y            raw panel coordinates
// Commands:
//   wait <ms> | tap <T> | longpress <T> [ms] | drag <T1> <T2> [ms]
//   press <T> | move <T> | release | scroll @id
//   text @id <value>         set textarea/label text (same as the BLE `text` command)
//   type "<value>" | key [Shortcut+][Shift+]Return   send SDL input in windowed runs
//   click <T> | finger <T> | wheel <T> <right> <down>   SDL pointer input
//   expect @id <value>       check widget value (a container: the text it shows); ranges: 20..30
//   expect @id contains <v>  substring of the value
//   expect <@id|"text"> :visible | :hidden   on screen, or hidden / scrolled out of view
//   expect @id :y <px>       its box in its parent's content (:x, :y, :w, :h); ranges: 20..30
//   expect $var <value>      check app state variable (TelaOS)
//   expect mem.<figure> <v>  the watch's memory: dram_|psram_ + free, min_free, largest,
//                            total, blocks, failed (ranges: 40000..999999)
//   expect mem.display_lines <v>   current LVGL draw buffer height
//   dram-until <bytes|release>    hold DRAM down to a target free size, or release it
//   mem                      log the watch's memory
//   > <console line>         type a line into the firmware serial console (TelaOS)
//   shot <name>              save <out>/<name>.png
//   tree <name> [bounds]     optional paint/clip diagnostics for WebView
//                            save <out>/<name>.json: widget tree with boxes, values and
//                            the ids the app gave its elements ("name"); the app's elements
//                            as its script sees them, with the boxes of their objects ("dom")
//   idle <name> <ms>         <ms> without a touch; what the panel redrew meanwhile into
//                            <out>/<name>.idle.json: pixels, refreshes, the areas redrawn
//   expect idle.px <v>       what the last idle saw: idle.px, idle.frames (ranges: 1..20)
//   expect slept.ms <v>      how long the board light-slept since power-on
//   log <text> | quit
#pragma once

#include "sim_panel.h"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace Sim {

// An element of the app (TelaOS: UI::Dom) and the object that draws it; depth 0: a page
struct DomNode {
    std::string tag;  // lower case
    std::string id;
    const lv_obj_t* obj = nullptr;  // none of its own: <b> in a paragraph
    int depth = 0;
};

// What the firmware under test exposes to the robot. Empty hooks = feature unavailable.
struct RobotHooks {
    std::function<lv_obj_t*(const std::string& id)> findById;
    std::function<bool(const std::string& var, std::string& value)> stateVar;
    std::function<void(const std::string& line)> console;
    std::function<bool(bool text, const std::string& value)> keyboard;
    std::function<bool(bool desktop)> displayMode;
    std::function<void(const std::string&, int, int, float, float)> pointer;
    // The id the app gave this object, or "" (generated ids are not names)
    std::function<std::string(const lv_obj_t* obj)> nameOf;
    // The watch's heaps: JSON for `tree` and `mem`, one figure for `expect mem.<figure>`
    std::function<bool(const std::string&)> dramUntil;
    std::function<std::string()> memJson;
    std::function<bool(const std::string& figure, double& value)> memValue;
    // The app's elements in the page order, each after its parent: `tree` writes them ("dom")
    std::function<std::vector<DomNode>()> domNodes;
    // Virtual ms the board light-slept since power-on: `expect slept.ms`
    std::function<uint64_t()> sleptMs;
};

class Robot {
public:
    // Must run the LVGL loop for `ms` of virtual time; returns false to stop.
    using Advance = std::function<bool(uint32_t ms)>;

    Robot(Panel& panel, Advance advance, std::filesystem::path out_dir, RobotHooks hooks = {});

    bool runFile(const std::filesystem::path& path);
    bool runText(const std::string& text, const std::string& origin = "--run");

    int passed() const { return passed_; }
    int failed() const { return failed_; }
    bool quitRequested() const { return quit_; }

private:
    struct Point {
        int x = 0;
        int y = 0;
    };

    bool exec(const std::vector<std::string>& a, const std::string& where);
    bool resolve(const std::string& target, Point& p, std::string& err);
    bool tap(const Point& p, uint32_t hold_ms);
    bool drag(const Point& from, const Point& to, uint32_t ms);
    bool saveTree(const std::filesystem::path& path, bool bounds);

    lv_obj_t* findById(const std::string& id) const;

    Panel& panel_;
    Advance advance_;
    std::filesystem::path out_dir_;
    RobotHooks hooks_;
    int passed_ = 0;
    int failed_ = 0;
    bool quit_ = false;
    uint64_t idle_px_ = 0;  // what the last `idle` saw redrawn
    uint32_t idle_frames_ = 0;
    bool idle_measured_ = false;
};

}  // namespace Sim
