// Model Manager - entry point, services and UI.
// The model scanning/loading core (skins.cpp, models.cpp), the game hooks (mm_local.cpp) and the
// colors (colors.cpp) come from Crests of Courage's "customize" feature (MIT), extracted for local use.

#include "mm.hpp"
#include "models.hpp"
#include "print.hpp"

#include "mods/service.hpp"
#include "mods/svc/config.h"
#include "mods/svc/hook.hpp"
#include "mods/svc/host.h"
#include "mods/svc/log.hpp"
#include "mods/svc/texture.h"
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
IMPORT_OPTIONAL_SERVICE(TextureService, svc_texture);

namespace {

using GroupFn = ModResult (*)(ModContext*, UiElementHandle, void*, ModError*);

UiWindowHandle s_window = 0;

// Models installed, rebuilt every time the window is built.
std::vector<std::string> s_names;
std::vector<std::string> s_titles;
std::vector<std::string> s_help;

const char* const kColorPresets[] = {
    "ab706e", "6382a0", "94749a", "ec8644", "b9ab00", "ec9fc8", "505154", "f8f7f4", "91723e",
};

const char* const kPartLabel[] = {"Body", "Face", "Head", "Hands"};
const int kMixParts = 4;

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

void add_text(UiElementHandle pane, const std::string& text) {
    // The UI keeps the pointer: texts live in a pool that is never shrunk.
    static std::vector<std::string*> s_pool;
    s_pool.push_back(new std::string(text));
    svc_ui->pane_add_text(mod_ctx, pane, s_pool.back()->c_str(), nullptr);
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

void add_group_or_section(UiElementHandle left, UiElementHandle detail, const char* title, GroupFn build,
    void* data = nullptr) {
    if (detail != 0) {
        UiGroupDesc group = UI_GROUP_DESC_INIT;
        group.label = title;
        group.build = build;
        group.user_data = data;
        if (svc_ui->pane_add_group(mod_ctx, left, detail, &group, nullptr) == MOD_OK) return;
        mm_log::warn("model_manager: [UI] could not add the '{}' group", title);
    }
    svc_ui->pane_add_section(mod_ctx, left, title);
    build(mod_ctx, left, data, nullptr);
}

void refresh_model_list() {
    s_names.clear();
    s_titles.clear();
    s_help.clear();
    for (int i = 0; i < skins_count(); ++i) {
        s_names.push_back(skins_name(i));
        s_titles.push_back(skins_title(i));
        s_help.push_back(escape_rml(skins_parts_text(i)));
    }
}

std::string worn_text() {
    if (skins_all_same("")) return "Wearing Link's own model.";
    for (size_t i = 0; i < s_names.size(); ++i) {
        if (skins_all_same(s_names[i].c_str())) return "Wearing " + s_titles[i] + ".";
    }
    return "Wearing a mix of models.";
}

// ---- dropdowns --------------------------------------------------------------------------------

// A dropdown listing "<none label>" plus every model that satisfies `fits`. The option strings must
// outlive the UI, so each dropdown owns a heap block that is never freed.
struct Choice {
    std::vector<std::string> options;
    std::vector<const char*> optionPtrs;
    std::vector<std::string> models;
};

Choice* make_choice(const char* noneLabel, bool (*fits)(const char*, void*), void* arg) {
    Choice* c = new Choice();
    c->options.push_back(noneLabel);
    for (size_t i = 0; i < s_names.size(); ++i) {
        if (!fits(s_names[i].c_str(), arg)) continue;
        c->options.push_back(s_titles[i]);
        c->models.push_back(s_names[i]);
    }
    for (const std::string& o : c->options) c->optionPtrs.push_back(o.c_str());
    return c;
}

int choice_index(const Choice* c, const std::string& worn) {
    for (size_t i = 0; i < c->models.size(); ++i) {
        if (c->models[i] == worn) return static_cast<int>(i) + 1;
    }
    return 0;
}

const char* choice_name(const Choice* c, int index) {
    return (index > 0 && index <= static_cast<int>(c->models.size())) ? c->models[index - 1].c_str() : "";
}

struct SlotArg {
    int slot;
};
struct PartArg {
    int outfit;
    int part;
};

bool fits_slot(const char* name, void* arg) {
    return skins_covers_slot(name, static_cast<SlotArg*>(arg)->slot);
}
bool fits_part(const char* name, void* arg) {
    const PartArg* a = static_cast<PartArg*>(arg);
    return skins_covers_part(name, a->outfit, a->part);
}

struct SlotDropdown {
    Choice* choice;
    int slot;
};
struct PartDropdown {
    Choice* choice;
    int outfit;
    int part;
};

void add_slot_dropdown(UiElementHandle pane, int slot, const char* label, const char* noneLabel) {
    SlotArg* arg = new SlotArg{slot};
    Choice* choice = make_choice(noneLabel, fits_slot, arg);
    if (choice->models.empty()) {
        delete choice;
        delete arg;
        return;
    }
    SlotDropdown* d = new SlotDropdown{choice, slot};
    UiControlDesc desc = UI_CONTROL_DESC_INIT;
    desc.kind = UI_CONTROL_DROPDOWN;
    desc.label = label;
    desc.options = choice->optionPtrs.data();
    desc.option_count = choice->optionPtrs.size();
    desc.user_data = d;
    desc.get = [](ModContext*, void* data, UiControlValue* value) {
        const SlotDropdown* d = static_cast<SlotDropdown*>(data);
        value->int_value = choice_index(d->choice, skins_local_slot(d->slot));
    };
    desc.set = [](ModContext*, void* data, const UiControlValue* value) {
        const SlotDropdown* d = static_cast<SlotDropdown*>(data);
        skins_set_local_slot(d->slot, choice_name(d->choice, static_cast<int>(value->int_value)));
    };
    add_control(pane, desc);
}

void add_part_dropdown(UiElementHandle pane, int outfit, int part) {
    PartArg* arg = new PartArg{outfit, part};
    Choice* choice = make_choice("Same as the whole outfit", fits_part, arg);
    if (choice->models.empty()) {
        delete choice;
        delete arg;
        return;
    }
    PartDropdown* d = new PartDropdown{choice, outfit, part};
    UiControlDesc desc = UI_CONTROL_DESC_INIT;
    desc.kind = UI_CONTROL_DROPDOWN;
    desc.label = kPartLabel[part];
    desc.options = choice->optionPtrs.data();
    desc.option_count = choice->optionPtrs.size();
    desc.user_data = d;
    desc.get = [](ModContext*, void* data, UiControlValue* value) {
        const PartDropdown* d = static_cast<PartDropdown*>(data);
        value->int_value = choice_index(d->choice, skins_part_choice(d->outfit, d->part));
    };
    desc.set = [](ModContext*, void* data, const UiControlValue* value) {
        const PartDropdown* d = static_cast<PartDropdown*>(data);
        skins_set_part_choice(d->outfit, d->part, choice_name(d->choice, static_cast<int>(value->int_value)));
    };
    add_control(pane, desc);
}

// ---- detail panes -----------------------------------------------------------------------------

template <int Outfit>
ModResult build_outfit_detail(ModContext*, UiElementHandle pane, void*, ModError*) {
    svc_ui->pane_add_section(mod_ctx, pane, skins_slot_label(skins_slot_for_outfit(Outfit)));
    add_slot_dropdown(pane, skins_slot_for_outfit(Outfit), "Whole outfit", "Default");
    if (Outfit == kSkinOutfitWolf) {
        add_part_dropdown(pane, Outfit, kSkinPartBody);
        add_text(pane, "The wolf is a single model.");
        return MOD_OK;
    }
    svc_ui->pane_add_section(mod_ctx, pane, "Mix and match pieces");
    add_text(pane,
        "Pick a different model for each piece. Pieces left on \"Same as the whole outfit\" follow "
        "the model chosen above.");
    for (int part = 0; part < kMixParts; ++part) add_part_dropdown(pane, Outfit, part);
    return MOD_OK;
}

ModResult build_equipment_detail(ModContext*, UiElementHandle pane, void*, ModError*) {
    svc_ui->pane_add_section(mod_ctx, pane, "Equipment");
    add_text(pane,
        "\"All equipment\" applies to every sword, shield and item. Choose one below to override a "
        "single item. Swords and shields are picked up the next time the game loads them (for example "
        "when you enter an area).");
    add_slot_dropdown(pane, kSkinChoiceEquipment, "All equipment", "Default");
    svc_ui->pane_add_section(mod_ctx, pane, "Swords and shields");
    for (int slot = kSkinChoiceWoodSword; slot <= kSkinChoiceOrdonShield; ++slot) {
        add_slot_dropdown(pane, slot, skins_slot_label(slot), "Same as all equipment");
    }
    svc_ui->pane_add_section(mod_ctx, pane, "Items");
    for (int slot = kSkinChoiceHookshot; slot < kSkinChoiceCount; ++slot) {
        add_slot_dropdown(pane, slot, skins_slot_label(slot), "Same as all equipment");
    }
    return MOD_OK;
}

void add_color(UiElementHandle pane, const char* label, ConfigVarHandle var) {
    if (var == 0) return;
    UiControlDesc desc = UI_CONTROL_DESC_INIT;
    desc.kind = UI_CONTROL_COLOR;
    desc.label = label;
    desc.binding = UI_BINDING_CONFIG_VAR;
    desc.config_var = var;
    desc.color_presets = kColorPresets;
    desc.color_preset_count = sizeof(kColorPresets) / sizeof(kColorPresets[0]);
    add_control(pane, desc);
}

ModResult build_colors_detail(ModContext*, UiElementHandle pane, void*, ModError*) {
    svc_ui->pane_add_section(mod_ctx, pane, "Colors");
    add_text(pane,
        "Recolors Link's clothes, hair and equipment. Works on the game's own textures and on custom "
        "models whose textures use the game's names. Leave a color unset to keep the original.");
    const char* group = "";
    for (int i = 0; i < colors_slot_count(); ++i) {
        const char* g = colors_slot_group(i);
        if (std::string(g) != group) {
            group = g;
            svc_ui->pane_add_section(mod_ctx, pane, g);
        }
        add_color(pane, colors_slot_label(i), colors_slot_var(i));
    }
    add_button(pane, "Reset all colors", [](ModContext*, void*) { colors_reset_mine(); },
        "Back to the original colors.");
    return MOD_OK;
}

// ---- window -----------------------------------------------------------------------------------

void on_window_closed(ModContext*, UiWindowHandle, void*) {
    s_window = 0;
}

void build_models(UiElementHandle left, UiElementHandle right) {
    refresh_model_list();

    add_text(left, worn_text());
    add_text(left, std::to_string(s_names.size()) + " model folder(s) in " + skins_folder_path());
    if (!skins_choice_available()) {
        add_text(left, "WARNING: choosing models is unavailable (config variables not registered).");
    }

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
    for (size_t i = 0; i < s_names.size(); ++i) {
        UiControlDesc desc = UI_CONTROL_DESC_INIT;
        desc.kind = UI_CONTROL_BUTTON;
        desc.label = s_titles[i].c_str();
        desc.help_rml = s_help[i].c_str();
        desc.user_data = reinterpret_cast<void*>(static_cast<intptr_t>(i));
        desc.on_pressed = [](ModContext*, void* d) {
            const size_t index = static_cast<size_t>(reinterpret_cast<intptr_t>(d));
            if (index < s_names.size()) skins_set_local_all(s_names[index].c_str());
        };
        desc.is_selected = [](ModContext*, void* d) {
            const size_t index = static_cast<size_t>(reinterpret_cast<intptr_t>(d));
            return index < s_names.size() && skins_all_same(s_names[index].c_str());
        };
        add_control(left, desc);
    }
    if (s_names.empty()) {
        add_text(left, "Nothing installed yet. Put a model folder in your models folder and press Reload.");
    }

    svc_ui->pane_add_section(mod_ctx, left, "Customize");
    add_group_or_section(left, right, "Hero's clothes", build_outfit_detail<kSkinOutfitHero>);
    add_group_or_section(left, right, "Ordon clothes", build_outfit_detail<kSkinOutfitOrdon>);
    add_group_or_section(left, right, "Zora armor", build_outfit_detail<kSkinOutfitZora>);
    add_group_or_section(left, right, "Magic armor", build_outfit_detail<kSkinOutfitMagic>);
    add_group_or_section(left, right, "Wolf", build_outfit_detail<kSkinOutfitWolf>);
    add_group_or_section(left, right, "Equipment", build_equipment_detail);
    add_group_or_section(left, right, "Colors", build_colors_detail);

    svc_ui->pane_add_section(mod_ctx, left, "Memory");
    if (skins_system_heap_var() != 0) {
        UiControlDesc desc = UI_CONTROL_DESC_INIT;
        desc.kind = UI_CONTROL_TOGGLE;
        desc.label = "Use the system heap";
        desc.binding = UI_BINDING_CONFIG_VAR;
        desc.config_var = skins_system_heap_var();
        desc.help_rml = "Loads models into the game's system memory, which is usually mostly empty. "
                        "Turn off only if the game becomes unstable.";
        add_control(left, desc);
    }
    if (skins_margin_var() != 0) {
        UiControlDesc desc = UI_CONTROL_DESC_INIT;
        desc.kind = UI_CONTROL_NUMBER;
        desc.label = "Memory margin";
        desc.binding = UI_BINDING_CONFIG_VAR;
        desc.config_var = skins_margin_var();
        desc.min = 0;
        desc.max = 16;
        desc.step = 1;
        desc.suffix = " MB";
        desc.help_rml = "Memory kept free on top of what a model needs while it loads. 0 is fine unless "
                        "the game crashes when changing models.";
        add_control(left, desc);
    }

    svc_ui->pane_add_section(mod_ctx, left, "Your models folder");
    if (skins_can_open_folder()) {
        add_button(left, "Open the folder", [](ModContext*, void*) { skins_open_folder(); });
    }
    add_button(left, "Reload",
        [](ModContext*, void*) {
            skins_refresh();
            const std::string text = std::to_string(skins_count()) +
                                     " model(s) found. Close and reopen this window to see the list.";
            mm_toast("Model Manager", text.c_str());
        },
        "Press after adding or changing a folder.");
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
        mm_log::warn("model_manager: failed to open the window");
    }
}

ModResult build_panel(ModContext*, UiElementHandle pane, void*, ModError*) {
    UiControlDesc open = UI_CONTROL_DESC_INIT;
    open.kind = UI_CONTROL_GROUP;
    open.label = "Open Model Manager";
    open.on_pressed = [](ModContext*, void*) { open_window(); };
    add_control(pane, open);

    svc_ui->pane_add_section(mod_ctx, pane, "Models folder");
    const std::string folder = skins_folder_path();
    svc_ui->pane_add_text(mod_ctx, pane, folder.empty() ? "(unavailable)" : folder.c_str(), nullptr);
    return MOD_OK;
}

}  // namespace

extern "C" {

MOD_EXPORT ModResult mod_initialize(ModError*) {
    mm_log::info("model_manager v{} starting", MODEL_MANAGER_VERSION);

    skins_init();
    colors_register_vars();
    colors_init();
    mm_local_init();

    UiModsPanelDesc panel = UI_MODS_PANEL_DESC_INIT;
    panel.build = build_panel;
    if (svc_ui->register_mods_panel(mod_ctx, &panel) != MOD_OK) {
        mm_log::warn("model_manager: failed to register the mods panel");
    }

    UiMenuTabDesc tab = UI_MENU_TAB_DESC_INIT;
    tab.label = "Models";
    tab.on_selected = [](ModContext*, void*) { open_window(); };
    UiMenuTabHandle handle = 0;
    if (svc_ui->register_menu_tab(mod_ctx, &tab, &handle) != MOD_OK) {
        mm_log::warn("model_manager: failed to add the menu bar tab");
    }
    return MOD_OK;
}

MOD_EXPORT ModResult mod_update(ModError*) {
    mm_local_update();
    return MOD_OK;
}

MOD_EXPORT ModResult mod_shutdown(ModError*) {
    mm_log::info("model_manager shut down");
    return MOD_OK;
}

}
