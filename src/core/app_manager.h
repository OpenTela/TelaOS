#pragma once

#include <Arduino.h>
#include <LittleFS.h>
#include <vector>
#include <string>
#include <memory>
#include "utils/psram_alloc.h"
#include "core/sys_paths.h"
#include "core/core.h"
#include "ui/ui_launcher.h"
#include "core/script_engine.h"
#include "core/script_manager.h"
#include "core/native_app.h"
#include "core/yaml_config.h"

/**
 * AppManager - Manages app loading and launcher
 */
namespace App {

struct AppInfo {
    P::String name;
    P::String title;
    P::String category;       // "game", "tool", etc. for icon fallback
    P::String iconPath;       // LVGL path, e.g. SYS_LVGL_PREFIX SYS_APPS "myapp/icon.png"
    enum Source { Bax, Native, IndexHtml, IndexHtm, NamedHtml, NamedHtm } source = Bax;
    NativeApp* nativePtr = nullptr;
    
    // Pre-decoded icon in PSRAM (zero DRAM allocations at render time)
    lv_image_dsc_t iconDsc = {};   // LVGL image descriptor
    uint8_t* iconData = nullptr;   // Raw pixel buffer in PSRAM
    bool hasIcon = false;
    
    bool isDocument() const { return source != Bax && source != Native; }
    P::String path() const;
};

class Manager {
public:
    static Manager& instance() {
        static Manager mgr;
        return mgr;
    }
    
    void init();
    bool launch(const P::String& name);
#ifdef TELAOS_SIM
#define TELA_APP_PREVIEW 1
#define TELA_HTML_DOCUMENT 1
    bool launchPreview(const P::String& path, bool htmlDocument = false);
#define TELA_APP_RELAYOUT 1
#if TELA_SUPPORT_JS
    bool hasDocumentScript() const { return m_scriptEngine && !m_scriptMgr; }
#endif
    void relayout(const char* html);
#define TELA_PAGE_INPUT 1
    void stepLauncherPage(int delta) { m_launcher.stepPage(delta); }
#endif
    void queueLaunch(const P::String& name) { m_pendingLaunch = name; }
    void returnToLauncher();
    void refreshApps();  // rescan + reload icons + re-render launcher if visible
    void processPendingLaunch();
    bool inLauncher() const { return m_inLauncher; }
    const P::String& currentApp() const { return m_currentApp; }
    size_t appTimers() const;  // FreeRTOS timers of the app's <timer> tags running now
    const P::Array<AppInfo>& apps() const { return m_apps; }
    
    YamlConfig systemConfig{"/system/config.yml", "SysConfig"};

private:
    Manager() = default;
    
    void mountLittleFS();
    void scanApps();
    void preloadIcons();
    void printAppList();
    void showLauncher();
    void stopScripts();
    bool loadApp(const P::String& path, bool htmlDocument = false);
    bool launchNative(NativeApp* app);
    
    // In PSRAM, with the icons. A std::vector is malloc's, and malloc puts what is under 4 KB in
    // DRAM: the 18 apps of data/, sorted into a list of exactly their size, are 2.4 KB on the watch
    P::Array<AppInfo> m_apps;
    std::unique_ptr<IScriptEngine> m_scriptEngine;
    std::unique_ptr<ScriptManager> m_scriptMgr;
    UI::Launcher m_launcher;
    
    bool m_inLauncher = true;
    P::String m_pendingLaunch;
    bool m_pendingReturnToLauncher = false;
    P::String m_currentApp;
    P::String m_currentAppTitle;
    NativeApp* m_currentNative = nullptr;
};

} // namespace App
