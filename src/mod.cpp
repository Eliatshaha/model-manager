// Model Manager - phase 1a: creates the models folder, scans it, and shows it in the UI
// (a panel in the Mods window and a "Models" tab in the menu bar).
// No model is replaced yet. That comes with the loader/hooks in the next commits.

#include "mods/service.hpp"
#include "mods/svc/host.h"
#include "mods/svc/log.hpp"
#include "mods/svc/ui.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

DEFINE_MOD();
IMPORT_SERVICE(LogService, svc_log);
IMPORT_OPTIONAL_SERVICE(HostService, svc_host);
IMPORT_SERVICE(UiService, svc_ui);

namespace {

namespace fs = std::filesystem;

struct ModelFolder {
    std::string name;
    std::string provides;  // e.g. "Hero, Wolf, Shield"
};

fs::path s_modelsDir;
bool s_haveDir = false;
std::vector<ModelFolder> s_folders;
UiWindowHandle s_window = 0;
UiElementHandle s_countText = 0;

// Works whether u8string() returns std::string (C++17) or std::u8string (C++20).
std::string to_utf8(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

bool path_exists(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}

bool resolve_models_dir() {
    if (svc_host == nullptr || !SERVICE_HAS(svc_host, HostService, data_dir)) return false;
    const char* dir = nullptr;
    if (svc_host->data_dir(mod_ctx, &dir) != MOD_OK || dir == nullptr) return false;
    s_modelsDir = fs::u8path(dir) / "models";
    std::error_code ec;
    fs::create_directories(s_modelsDir, ec);
    return !ec;
}

void write_readme_once() {
    const fs::path readme = s_modelsDir / "README.txt";
    if (path_exists(readme)) return;
    FILE* f = nullptr;
#if defined(_WIN32)
    f = _wfopen(readme.c_str(), L"wb");
#else
    f = std::fopen(readme.c_str(), "wb");
#endif
    if (f == nullptr) return;
    const char* text =
        "Model Manager - models folder\r\n"
        "\r\n"
        "Put one folder per model here, for example models/MyModel/ containing:\r\n"
        "  body.bmd face.bmd head.bmd hands.bmd sword.bmd shield.bmd   (Hero tunic)\r\n"
        "  ordon/  zora/  magic/  wolf/                                 (same part names)\r\n"
        "  equipment/<original game file name>                          (e.g. al_sha.bmd)\r\n"
        "  model.txt (optional: name / author / about)\r\n"
        "\r\n"
        "Model files can contain data derived from Nintendo's game. Do not redistribute them.\r\n";
    std::fwrite(text, 1, std::char_traits<char>::length(text), f);
    std::fclose(f);
}

std::string describe(const fs::path& dir) {
    std::string out;
    const auto add = [&](const char* label) {
        if (!out.empty()) out += ", ";
        out += label;
    };
    if (path_exists(dir / "body.bmd") || path_exists(dir / "head.bmd")) add("Hero");
    if (path_exists(dir / "ordon")) add("Ordon");
    if (path_exists(dir / "zora")) add("Zora");
    if (path_exists(dir / "magic")) add("Magic Armor");
    if (path_exists(dir / "wolf")) add("Wolf");
    if (path_exists(dir / "equipment")) add("Equipment");
    if (out.empty()) out = "nothing recognised yet";
    return out;
}

void rescan() {
    s_folders.clear();
    if (!s_haveDir) return;
    std::error_code ec;
    for (fs::directory_iterator it(s_modelsDir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code ec2;
        if (!it->is_directory(ec2)) continue;
        ModelFolder folder;
        folder.name = to_utf8(it->path().filename());
        folder.provides = describe(it->path());
        s_folders.push_back(std::move(folder));
    }
    std::sort(s_folders.begin(), s_folders.end(),
        [](const ModelFolder& a, const ModelFolder& b) { return a.name < b.name; });
    mods::log::info("model_manager: {} model folder(s) in {}", s_folders.size(),
        to_utf8(s_modelsDir));
}

std::string count_text() {
    if (!s_haveDir) return "The mod data folder is not available.";
    return std::to_string(s_folders.size()) + " model folder(s) found.";
}

// ---- UI ----------------------------------------------------------------------------------------

void open_window();

void on_window_closed(ModContext*, UiWindowHandle, void*) {
    s_window = 0;
}

ModResult tab_models(ModContext*, UiWindowHandle, UiElementHandle left, UiElementHandle right,
    void*, ModError*) {
    svc_ui->pane_add_section(mod_ctx, left, "Installed models");
    if (s_folders.empty()) {
        svc_ui->pane_add_text(mod_ctx, left, "No models yet.", nullptr);
    }
    for (const ModelFolder& f : s_folders) {
        const std::string line = f.name + "  -  " + f.provides;
        svc_ui->pane_add_text(mod_ctx, left, line.c_str(), nullptr);
    }

    svc_ui->pane_add_section(mod_ctx, right, "Models folder");
    const std::string path = s_haveDir ? to_utf8(s_modelsDir) : std::string("(unavailable)");
    svc_ui->pane_add_text(mod_ctx, right, path.c_str(), nullptr);
    svc_ui->pane_add_text(mod_ctx, right,
        "Drop one folder per model there and press Rescan in the Mods window. "
        "Choosing and applying models arrives in the next version.",
        nullptr);
    return MOD_OK;
}

void open_window() {
    if (s_window != 0) return;
    rescan();

    UiTabDesc tabs[1];
    tabs[0] = UI_TAB_DESC_INIT;
    tabs[0].title = "Models";
    tabs[0].build = tab_models;

    UiWindowDesc desc = UI_WINDOW_DESC_INIT;
    desc.tabs = tabs;
    desc.tab_count = 1;
    desc.on_closed = on_window_closed;
    if (svc_ui->window_push(mod_ctx, &desc, &s_window) != MOD_OK) {
        s_window = 0;
        mods::log::warn("model_manager: failed to open the window");
    }
}

ModResult build_panel(ModContext*, UiElementHandle pane, void*, ModError*) {
    UiControlDesc open = UI_CONTROL_DESC_INIT;
    open.kind = UI_CONTROL_GROUP;
    open.label = "Open Model Manager";
    open.on_pressed = [](ModContext*, void*) { open_window(); };
    svc_ui->pane_add_control(mod_ctx, pane, &open, nullptr);

    svc_ui->pane_add_section(mod_ctx, pane, "Models folder");
    const std::string path = s_haveDir ? to_utf8(s_modelsDir) : std::string("(unavailable)");
    svc_ui->pane_add_text(mod_ctx, pane, path.c_str(), nullptr);

    const std::string count = count_text();
    svc_ui->pane_add_text(mod_ctx, pane, count.c_str(), &s_countText);

    UiControlDesc rescanButton = UI_CONTROL_DESC_INIT;
    rescanButton.kind = UI_CONTROL_BUTTON;
    rescanButton.label = "Rescan";
    rescanButton.on_pressed = [](ModContext*, void*) {
        rescan();
        const std::string text = count_text();
        if (s_countText != 0) svc_ui->elem_set_text(mod_ctx, s_countText, text.c_str());
    };
    svc_ui->pane_add_control(mod_ctx, pane, &rescanButton, nullptr);
    return MOD_OK;
}

}  // namespace

extern "C" {

MOD_EXPORT ModResult mod_initialize(ModError*) {
    mods::log::info("model_manager v{} starting", MODEL_MANAGER_VERSION);

    s_haveDir = resolve_models_dir();
    if (s_haveDir) {
        write_readme_once();
        rescan();
    } else {
        mods::log::warn("model_manager: could not create the models folder");
    }

    UiModsPanelDesc panel = UI_MODS_PANEL_DESC_INIT;
    panel.build = build_panel;
    if (svc_ui->register_mods_panel(mod_ctx, &panel) != MOD_OK) {
        mods::log::warn("model_manager: failed to register the mods panel");
    }

    UiMenuTabDesc tab = UI_MENU_TAB_DESC_INIT;
    tab.label = "Models";
    tab.on_selected = [](ModContext*, void*) { open_window(); };
    UiMenuTabHandle handle = 0;
    if (svc_ui->register_menu_tab(mod_ctx, &tab, &handle) != MOD_OK) {
        mods::log::warn("model_manager: failed to add the menu bar tab");
    }
    return MOD_OK;
}

MOD_EXPORT ModResult mod_update(ModError*) {
    return MOD_OK;
}

MOD_EXPORT ModResult mod_shutdown(ModError*) {
    mods::log::info("model_manager shut down");
    return MOD_OK;
}

}
