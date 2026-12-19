#pragma once

#include <cstddef>
#include <string>
#include <vector>

struct SDL_Window;
struct SDL_Renderer;
union SDL_Event;

namespace Sim {

class FsViewer {
public:
    bool open(SDL_Window* owner);
    bool handle(const SDL_Event& event);
    void close();

private:
    struct Entry {
        enum class Kind { File, Folder, Parent };
        std::string name;
        size_t size;
        Kind kind;
    };

    void load();
    void dismiss();
    void up();
    void enter();
    void moveSelection(int row);
    void draw();
    int rowsVisible() const;

    SDL_Window* window_ = nullptr;
    SDL_Window* owner_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    std::string folder_ = "/";
    std::vector<Entry> entries_;
    int selected_ = 0;
    int first_ = 0;
};

class FsStatsWindow {
public:
    bool open(SDL_Window* owner);
    bool handle(const SDL_Event& event);
    void close();

private:
    void dismiss();
    void draw();
    void copyProfilePath() const;
    void openProfileDirectory() const;

    SDL_Window* window_ = nullptr;
    SDL_Window* owner_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    int scroll_ = 0;
};

}  // namespace Sim
