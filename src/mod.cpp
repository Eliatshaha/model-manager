// Model Manager - entry point, services and UI.
// The model scanning/loading core (skins.cpp, models.cpp) and the game hooks (mm_local.cpp) come from
// Crests of Courage's "customize" feature (MIT), extracted for local use and made more reliable.

#include "mm.hpp"
#include "models.hpp"
#include "print.hpp"

#include "mods/service.hpp"
#include "mods/svc/config.h"
#include "mods/svc/hook.hpp"
#include "mods/svc/host.h"
#include "mods/svc/log.hpp"
#include "mods/svc/overlay.h"
#include "mods/svc/resource.h"
#include "mods/svc/ui.h"

#include <cstdint>
#include <string>
#include <vector>

DEFINE_MOD();
IMPORT_SERVICE(LogService, svc_log);
IMPORT_SERVICE(ConfigService, svc_config);
IMPORT_SERVICE(HookService, svc_hook);
IMPORT_SERVICE(UiService, svc_ui);
IMPORT_OPTIONAL_SERVICE(HostService, svc_host);
IMPORT_OPTIONAL_SERVICE(OverlayService, svc_overlay);
IMPORT_OPTIONAL_SERVICE(ResourceService, svc_resource);

namespace {

UiWindowHandle s_window = 0;

std::vector<std::string> s_modelNames;
std::vector<std::string> s_modelTitles;
std::vector<std::string> s_modelHelp;

// Slots shown as "mix and match" dropdowns (item slots follow Equipment for now).
const int kShownSlots[] = {kSkinChoiceHero, kSkinChoiceOrdon, kSkinChoiceZora, kSkinChoiceMagic,
    kSkinChoiceWolf, kSkinChoiceEquipment};
const int kShownSlotCount = static_cast<int>(sizeof(kShownSlots) / sizeof(kShownSlots[0]));

std::vector<std::string> s_slotOptions[kSkinChoiceCount];
std::vector<const char*> s_slotOptionPtrs[kSkinChoiceCount];
std::vector<std::string> s_slotModelNames[kSkinChoiceCount];

std::string escape_rml(const std::string& in) {
    std::string out;
    for (char c : in) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out.push_back(c); break;
        }
    }
    return out;
}

void add_control(UiElementHandle pane, UiControlDesc& desc) {
    svc_ui->pane_add_control(mod_ctx, pane, &desc, nullptr);
}

void add_button(UiElementHandle pane, const char* label, void (*onPressed)(ModContext*, void*),
    const char* help = nullptr) {
    UiControlDesc desc = UI_CONTROL_DESC_INIT;
    desc.kind = UI_CONTROL_BUTTON;
    desc.label = label;
    desc.on_pressed = onPressed;
    if (help != nullptr) desc.help_rml = help;
    add_control(pane, desc);
}

std::string worn_text() {
    if (skins_all_same("")) return "Wearing Link's own model.";
    for (int i = 0; i < skins_count(); ++i) {
        if (skins_hidden(i)) continue;
        if (skins_all_same(skins_name(i))) return "Wearing " + skins_title(i) + ".";
    }
    return "Wearing a mix of models.";
}

void add_slot_dropdown(UiElementHandle pane, int slot) {
    s_slotOptions[slot].clear();
    s_slotOptionPtrs[slot].clear();
    s_slotModelNames[slot].clear();

    s_slotOptions[slot].push_back("Default");
    for (size_t i = 0; i < s_modelNames.size(); ++i) {
        if (!skins_covers_slot(s_modelNames[i].c_str(), slot)) continue;
        s_slotOptions[slot].push_back(s_modelTitles[i]);
        s_slotModelNames[slot].push_back(s_modelNames[i]);
    }
    for (const std::string& option : s_slotOptions[slot]) s_slotOptionPtrs[slot].push_back(option.c_str());
    if (s_slotModelNames[slot].empty()) return;

    UiControlDesc desc = UI_CONTROL_DESC_INIT;
    desc.kind = UI_CONTROL_DROPDOWN;
    desc.label = skins_slot_label(slot);
    desc.options = s_slotOptionPtrs[slot].data();
    desc.option_count = s_slotOptionPtrs[slot].size();
    desc.user_data = reinterpret_cast<void*>(static_cast<intptr_t>(slot));
    desc.get = [](ModContext*, void* data, UiControlValue* value) {
        const int slot = static_cast<int>(reinterpret_cast<intptr_t>(data));
        const std::string worn = skins_local_slot(slot);
        int index = 0;
        for (size_t i = 0; i < s_slotModelNames[slot].size(); ++i) {
            if (s_slotModelNames[slot][i] == worn) index = static_cast<int>(i) + 1;
        }
        value->int_value = index;
    };
    desc.set = [](ModContext*, void* data, const UiControlValue* value) {
        const int slot = static_cast<int>(reinterpret_cast<intptr_t>(data));
        const int index = static_cast<int>(value->int_value);
        const bool known = index > 0 && index <= static_cast<int>(s_slotModelNames[slot].size());
        skins_set_local_slot(slot, known ? s_slotModelNames[slot][index - 1].c_str() : "");
    };
    add_control(pane, desc);
}

void on_window_closed(ModContext*, UiWindowHandle, void*) {
    s_window = 0;
}

void build_models(UiElementHandle left, UiElementHandle right) {
    s_modelNames.clear();
    s_modelTitles.clear();
    s_modelHelp.clear();
    for (int i = 0; i < skins_count(); ++i) {
        if (skins_hidden(i)) continue;
        s_modelNames.push_back(skins_name(i));
        s_modelTitles.push_back(skins_title(i));
        s_modelHelp.push_back(escape_rml(skins_parts_text(i)));
    }

    static std::string s_worn;
    s_worn = worn_text();
    svc_ui->pane_add_text(mod_ctx, left, s_worn.c_str(), nullptr);

    // Status line: makes "I cannot choose a model" diagnosable without opening any log.
    static std::string s_status;
    s_status = std::to_string(s_modelNames.size()) + " model folder(s) found in " + skins_folder_path();
    if (!skins_choice_available()) s_status += "  |  WARNING: choosing models is unavailable (config variables not registered)";
    svc_ui->pane_add_text(mod_ctx, left, s_status.c_str(), nullptr);

    svc_ui->pane_add_section(mod_ctx, left, "Presets");
    {
        UiControlDesc desc = UI_CONTROL_DESC_INIT;
        desc.kind = UI_CONTROL_BUTTON;
        desc.label = "Link";
        desc.help_rml = "Link as the game draws him.";
        desc.on_pressed = [](ModContext*, void*) { skins_set_local_all(""); };
        desc.is_selected = [](ModContext*, void*) { return skins_all_same(""); };
        add_control(left, desc);
    }
    for (size_t i = 0; i < s_modelNames.size(); ++i) {
        UiControlDesc desc = UI_CONTROL_DESC_INIT;
        desc.kind = UI_CONTROL_BUTTON;
        desc.label = s_modelTitles[i].c_str();
        desc.help_rml = s_modelHelp[i].c_str();
        desc.user_data = reinterpret_cast<void*>(static_cast<intptr_t>(i));
        desc.on_pressed = [](ModContext*, void* d) {
            const size_t index = static_cast<size_t>(reinterpret_cast<intptr_t>(d));
            if (index < s_modelNames.size()) skins_set_local_all(s_modelNames[index].c_str());
        };
        desc.is_selected = [](ModContext*, void* d) {
            const size_t index = static_cast<size_t>(reinterpret_cast<intptr_t>(d));
            return index < s_modelNames.size() && skins_all_same(s_modelNames[index].c_str());
        };
        add_control(left, desc);
    }
    if (s_modelNames.empty()) {
        svc_ui->pane_add_text(mod_ctx, left,
            "Nothing installed yet. Put a model folder in the folder below and press Reload.", nullptr);
    }

    svc_ui->pane_add_section(mod_ctx, left, "Mix and match");
    for (int i = 0; i < kShownSlotCount; ++i) add_slot_dropdown(left, kShownSlots[i]);

    svc_ui->pane_add_section(mod_ctx, left, "Your models folder");
    if (skins_can_open_folder()) {
        add_button(left, "Open the folder", [](ModContext*, void*) { skins_open_folder(); });
    } else {
        static std::string s_folder;
        s_folder = skins_folder_path();
        if (!s_folder.empty()) svc_ui->pane_add_text(mod_ctx, left, s_folder.c_str(), nullptr);
    }
    add_button(left, "Reload",
        [](ModContext*, void*) {
            skins_refresh();
            const std::string text = std::to_string(skins_count()) + " model(s) found. Close and reopen this window to see the list.";
            coop_toast("Model Manager", text.c_str());
        },
        "Press after adding or changing a folder.");

    svc_ui->pane_add_section(mod_ctx, right, "How it works");
    svc_ui->pane_add_text(mod_ctx, right,
        "A preset applies one model to every outfit it covers. Mix and match lets you choose a "
        "different model for each outfit. Changes show up right away.", nullptr);
    svc_ui->pane_add_text(mod_ctx, right,
        "If a model is too big for the memory the game has free at that moment, Model Manager keeps the "
        "game's own model and tries again in a few seconds. Details are in model-manager.log.", nullptr);
}

ModResult tab_models(ModContext*, UiWindowHandle, UiElementHandle left, UiElementHandle right, void*,
    ModError*) {
    build_models(left, right);
    return MOD_OK;
}

void open_window() {
    if (s_window != 0) return;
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
        coop_log::warn("model_manager: failed to open the window");
    }
}

ModResult build_panel(ModContext*, UiElementHandle pane, void*, ModError*) {
    UiControlDesc open = UI_CONTROL_DESC_INIT;
    open.kind = UI_CONTROL_GROUP;
    open.label = "Open Model Manager";
    open.on_pressed = [](ModContext*, void*) { open_window(); };
    add_control(pane, open);

    svc_ui->pane_add_section(mod_ctx, pane, "Models folder");
    static std::string s_folder;
    s_folder = skins_folder_path();
    svc_ui->pane_add_text(mod_ctx, pane, s_folder.empty() ? "(unavailable)" : s_folder.c_str(), nullptr);
    return MOD_OK;
}

}  // namespace

extern "C" {

MOD_EXPORT ModResult mod_initialize(ModError*) {
    coop_log::info("model_manager v{} starting", MODEL_MANAGER_VERSION);

    skins_init();
    mm_local_init();

    UiModsPanelDesc panel = UI_MODS_PANEL_DESC_INIT;
    panel.build = build_panel;
    if (svc_ui->register_mods_panel(mod_ctx, &panel) != MOD_OK) {
        coop_log::warn("model_manager: failed to register the mods panel");
    }

    UiMenuTabDesc tab = UI_MENU_TAB_DESC_INIT;
    tab.label = "Models";
    tab.on_selected = [](ModContext*, void*) { open_window(); };
    UiMenuTabHandle handle = 0;
    if (svc_ui->register_menu_tab(mod_ctx, &tab, &handle) != MOD_OK) {
        coop_log::warn("model_manager: failed to add the menu bar tab");
    }
    return MOD_OK;
}

MOD_EXPORT ModResult mod_update(ModError*) {
    mm_local_update();
    return MOD_OK;
}

MOD_EXPORT ModResult mod_shutdown(ModError*) {
    coop_log::info("model_manager shut down");
    return MOD_OK;
}

}
