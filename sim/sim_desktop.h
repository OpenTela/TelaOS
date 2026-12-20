#pragma once

#include "sim_window.h"

namespace Sim {

class Desktop {
public:
    Desktop(Window& window, Panel& panel, PanelConfig board);
    void start(const std::filesystem::path& profile, int requestedZoom, bool boardRequested, bool smoothing,
               int requestedPercent, int requestedColorBits, bool allowEmbeddedIcons);
    bool pumpActions();
    bool desktopMode() const { return desktop_; }
    bool open(const std::filesystem::path& path);

private:
    bool applyDisplay(bool running, WindowCommand change = WindowCommand::None);
    void returnHome();
    void refresh();
    void save() const;
    void load();

    Window& window_;
    Panel& panel_;
    ScrollController scroll_;
    PanelConfig board_;
    std::filesystem::path settings_;
    std::filesystem::path currentFile_;
    bool desktop_ = true;
    bool smoothing_ = true;
    bool allowEmbeddedIcons_ = true;
    int zoom_ = 1;
    int percent_ = 0;
    int colorBits_ = 0;
    int appliedDensity_ = 0;
    int appliedZoom_ = 1;
    std::vector<std::filesystem::path> recent_;
};

}  // namespace Sim
