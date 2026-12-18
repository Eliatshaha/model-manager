

#include "mm.hpp"
#include "models.hpp"
#include "print.hpp"
#include "util.hpp"

#include "mods/api.h"
#include "mods/service.hpp"
#include "mods/svc/config.h"
#include "mods/svc/host.h"

#include "d/actor/d_a_alink.h"
#include "d/d_com_inf_game.h"
#include "d/d_item_data.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(_WIN32) || (defined(__APPLE__) && TARGET_OS_OSX) ||     (defined(__linux__) && !defined(__ANDROID__))
#define MM_HAS_FILE_MANAGER 1
#else
#define MM_HAS_FILE_MANAGER 0
#endif

namespace {

const bool kCanOpenFolder = MM_HAS_FILE_MANAGER != 0;

const char* const kPartFile[kSkinPartCount] = {
    "body.bmd", "face.bmd", "head.bmd", "hands.bmd", "sword.bmd", "shield.bmd"};

const char* const kOutfitDir[kSkinOutfitCount] = {"", "ordon", "zora", "magic", "wolf"};

struct Skin {
    std::string name;

    std::string title;
    std::string author;
    std::string about;
    std::string path;
    bool has[kSkinOutfitCount][kSkinPartCount] = {};

    bool hasEquipment = false;
    bool hasCutscenes = false;
};

std::vector<Skin> s_skins;
bool s_scanned = false;

struct LoadedPart {
    std::string skin;
    int outfit = 0;
    int part = 0;
    bool forLink = false;
    J3DModelData* data = nullptr;
    bool failed = false;
    bool transient = false;  // failed only for lack of memory: retry later
    int attempts = 0;
    std::chrono::steady_clock::time_point retryAt{};
    std::chrono::steady_clock::time_point lastAsked{};
};
std::vector<LoadedPart> s_loadedParts;

struct LoadedCutscene {
    std::string skin;
    std::string file;
    J3DModelData* data = nullptr;
    bool failed = false;
    bool transient = false;
    int attempts = 0;
    std::chrono::steady_clock::time_point retryAt{};
};
std::vector<LoadedCutscene> s_loadedCutscenes;

// Failures caused by lack of memory are retried with backoff (1, 2, 5, 10 s, then every 10 s).
// Any other failure (missing file, not a model, wrong counts) is permanent until the user rescans.
template <class T>
void note_failure(T& entry, bool transient) {
    static const int kBackoffSeconds[] = {1, 2, 5, 10};
    entry.failed = true;
    entry.transient = transient;
    ++entry.attempts;
    const int idx = entry.attempts - 1 < 3 ? entry.attempts - 1 : 3;
    entry.retryAt = std::chrono::steady_clock::now() + std::chrono::seconds(kBackoffSeconds[idx]);
}

template <class T>
bool retry_due(const T& entry) {
    return entry.failed && entry.transient && std::chrono::steady_clock::now() >= entry.retryAt;
}

bool s_retryNow = false;  // set on scene change: the heap looks different, try again at once

const char* const kSlotVarName[kSkinChoiceCount] = {
    "model_hero", "model_ordon", "model_zora", "model_magic",
    "model_wolf", "model_equipment", "model_cutscenes", "model_voice",
    "model_sword_wood", "model_sword_ordon", "model_sword_master",
    "model_shield_hylian", "model_shield_ordon",
    "model_hookshot", "model_boomerang", "model_bombs", "model_bow", "model_slingshot",
    "model_ball_chain", "model_spinner", "model_fishing_rod", "model_bottle",
};
const char* const kSlotLabel[kSkinChoiceCount] = {
    "Hero's clothes", "Ordon clothes", "Zora armor", "Magic armor",
    "Wolf", "Equipment", "Cutscenes", "Voice",
    "Wooden Sword", "Ordon Sword", "Master Sword", "Hylian Shield", "Ordon Shield",
    "Clawshot", "Boomerang", "Bombs", "Bow", "Slingshot",
    "Ball and Chain", "Spinner", "Dominion Rod", "Bottle",
};

struct EquipSlotFile {
    const char* file;
    int slot;
};
const EquipSlotFile kEquipSlotFiles[] = {
    {"al_swb.bmd", kSkinChoiceWoodSword},
    {"al_swa.bmd", kSkinChoiceOrdonSword},
    {"al_poda.bmd", kSkinChoiceOrdonSword},
    {"al_swm.bmd", kSkinChoiceMasterSword},
    {"al_podm.bmd", kSkinChoiceMasterSword},
    {"o_al_swm.bmd", kSkinChoiceMasterSword},
    {"al_sha.bmd", kSkinChoiceHylianShield},

    {"al_shb.bmd", kSkinChoiceOrdonShield},
    {"al_shc.bmd", kSkinChoiceOrdonShield},

};
ConfigVarHandle s_slotVar[kSkinChoiceCount] = {};

bool models_dir(std::filesystem::path& out) {
    if (svc_host == nullptr || !SERVICE_HAS(svc_host, HostService, data_dir)) return false;
    const char* dir = nullptr;
    if (svc_host->data_dir(mod_ctx, &dir) != MOD_OK || dir == nullptr) return false;
    out = std::filesystem::u8path(dir) / "models";
    std::error_code ec;
    std::filesystem::create_directories(out, ec);
    return !ec;
}

void read_about(const std::filesystem::path& dir, Skin& skin) {
    std::ifstream file(dir / "model.txt");
    if (!file) return;
    std::string line;
    while (std::getline(file, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string value = line.substr(eq + 1);
        const auto trim = [](std::string& t) {
            while (!t.empty() && (t.front() == ' ' || t.front() == '\t')) t.erase(t.begin());
            while (!t.empty() && (t.back() == ' ' || t.back() == '\t' || t.back() == '\r')) {
                t.pop_back();
            }
        };
        trim(key);
        trim(value);
        if (key == "name") skin.title = value;
        else if (key == "by" || key == "author") skin.author = value;
        else if (key == "about") skin.about = value;
    }
}

bool scan_one(const std::filesystem::path& path, Skin& skin) {
    skin.name = path_text(path.filename());
    skin.path = path_text(path);
    read_about(path, skin);
    if (skin.name.size() >= kSkinNameMax) skin.name.resize(kSkinNameMax - 1);
    bool any = false;
    for (int o = 0; o < kSkinOutfitCount; ++o) {
        const std::filesystem::path dir =
            kOutfitDir[o][0] == '\0' ? path : path / kOutfitDir[o];
        for (int i = 0; i < kSkinPartCount; ++i) {
            std::error_code fec;
            std::filesystem::file_size(dir / kPartFile[i], fec);
            if (fec) continue;
            skin.has[o][i] = true;
            any = true;
        }
    }
    std::error_code dec;
    skin.hasEquipment = is_directory_ci(path / "equipment", dec) && !dec &&
        !std::filesystem::is_empty(path / "equipment", dec);
    skin.hasCutscenes = is_directory_ci(path / "cutscene", dec) && !dec &&
        !std::filesystem::is_empty(path / "cutscene", dec);

    return any || skin.hasEquipment || skin.hasCutscenes;
}

void scan_dir(const std::filesystem::path& dir, int& count) {
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(path_ci(dir), ec)) {
        if (!entry.is_directory()) continue;
        Skin skin;
        if (!scan_one(entry.path(), skin)) continue;

        bool taken = false;
        for (const Skin& have : s_skins) taken = taken || have.name == skin.name;
        if (taken) continue;
        s_skins.push_back(std::move(skin));
        ++count;
    }
}

void rescan() {
    s_skins.clear();
    s_scanned = true;
    int found = 0;



    std::filesystem::path dir;
    if (models_dir(dir)) scan_dir(dir, found);
    std::sort(s_skins.begin(), s_skins.end(),
        [](const Skin& a, const Skin& b) { return a.name < b.name; });
    mm_log::info("model_manager: [SKIN] {} model(s) in {}", s_skins.size(), path_text(dir));
}

const Skin* find(const char* name) {
    if (name == nullptr || name[0] == '\0') return nullptr;
    if (!s_scanned) rescan();
    for (const Skin& s : s_skins) {
        if (s.name == name) return &s;
    }
    return nullptr;
}

void forget_failures() {
    for (size_t i = 0; i < s_loadedParts.size();) {
        if (s_loadedParts[i].failed) {
            s_loadedParts.erase(s_loadedParts.begin() + static_cast<long>(i));
        } else {
            ++i;
        }
    }
    for (size_t i = 0; i < s_loadedCutscenes.size();) {
        if (s_loadedCutscenes[i].failed) {
            s_loadedCutscenes.erase(s_loadedCutscenes.begin() + static_cast<long>(i));
        } else {
            ++i;
        }
    }
}

}

ConfigVarHandle s_noLocalSkinVar = 0;
ConfigVarHandle s_marginVar = 0;
ConfigVarHandle s_sysHeapVar = 0;

// Per-part choices (outfit x body/face/head/hands). Empty = the model chosen for the whole outfit.
const int kMixParts = 4;
const char* const kOutfitVarName[kSkinOutfitCount] = {"hero", "ordon", "zora", "magic", "wolf"};
const char* const kPartVarName[kMixParts] = {"body", "face", "head", "hands"};
ConfigVarHandle s_partVar[kSkinOutfitCount][kMixParts] = {};

void skins_init() {
    models_warp_guard_init();
    for (int i = 0; i < kSkinChoiceCount; ++i) {
        ConfigVarDesc desc = CONFIG_VAR_DESC_INIT;
        desc.name = kSlotVarName[i];
        desc.type = CONFIG_VAR_STRING;
        desc.default_string = "";
        if (svc_config == nullptr ||
            svc_config->register_var(mod_ctx, &desc, &s_slotVar[i]) != MOD_OK) {
            s_slotVar[i] = 0;
            mm_log::warn("model_manager: [SKIN] could not register the config variable '{}': "
                           "choosing a model for that slot will not work", kSlotVarName[i]);
        }
    }
    ConfigVarDesc noLocal = CONFIG_VAR_DESC_INIT;
    noLocal.name = "debug_no_local_skin";
    noLocal.type = CONFIG_VAR_BOOL;
    noLocal.default_bool = false;
    if (svc_config == nullptr ||
        svc_config->register_var(mod_ctx, &noLocal, &s_noLocalSkinVar) != MOD_OK) {
        s_noLocalSkinVar = 0;
    }

    ConfigVarDesc margin = CONFIG_VAR_DESC_INIT;
    margin.name = "heap_margin_mb";
    margin.type = CONFIG_VAR_INT;
    margin.default_int = 0;
    if (svc_config == nullptr || svc_config->register_var(mod_ctx, &margin, &s_marginVar) != MOD_OK) {
        s_marginVar = 0;
    }

    ConfigVarDesc sysHeap = CONFIG_VAR_DESC_INIT;
    sysHeap.name = "use_system_heap";
    sysHeap.type = CONFIG_VAR_BOOL;
    sysHeap.default_bool = true;
    if (svc_config == nullptr || svc_config->register_var(mod_ctx, &sysHeap, &s_sysHeapVar) != MOD_OK) {
        s_sysHeapVar = 0;
    }

    // Per-part choices: which model supplies body / face / head / hands of each outfit.
    for (int o = 0; o < kSkinOutfitCount; ++o) {
        for (int p = 0; p < kMixParts; ++p) {
            s_partVar[o][p] = 0;
            if (o == kSkinOutfitWolf && p != kSkinPartBody) continue;  // the wolf is a single body
            const std::string name = std::string("part_") + kOutfitVarName[o] + "_" + kPartVarName[p];
            ConfigVarDesc desc = CONFIG_VAR_DESC_INIT;
            desc.name = name.c_str();
            desc.type = CONFIG_VAR_STRING;
            desc.default_string = "";
            if (svc_config == nullptr || svc_config->register_var(mod_ctx, &desc, &s_partVar[o][p]) != MOD_OK) {
                s_partVar[o][p] = 0;
            }
        }
    }

    rescan();
}

void skins_refresh() {
    rescan();
    forget_failures();
}

int skins_count() {
    if (!s_scanned) rescan();
    return static_cast<int>(s_skins.size());
}

const char* skins_name(int index) {
    if (!s_scanned) rescan();
    if (index < 0 || index >= static_cast<int>(s_skins.size())) return "";
    return s_skins[index].name.c_str();
}

std::string skins_title(int index) {
    if (!s_scanned) rescan();
    if (index < 0 || index >= static_cast<int>(s_skins.size())) return "";
    return s_skins[index].title.empty() ? s_skins[index].name : s_skins[index].title;
}

std::string skins_about_text(int index) {
    if (!s_scanned) rescan();
    if (index < 0 || index >= static_cast<int>(s_skins.size())) return "";
    const Skin& skin = s_skins[index];
    std::string out;
    if (!skin.author.empty()) out += "By " + skin.author + ". ";
    if (!skin.about.empty()) out += skin.about + " ";
    out += "Covers " + skins_parts_text(index) + ".";
    return out;
}

struct EquipName {
    const char* file;
    const char* label;
};

const EquipName kEquipNames[] = {

    {"al_swb.bmd", "Wooden Sword"},
    {"al_swa.bmd", "Ordon Sword"},
    {"al_swm.bmd", "Master Sword"},
    {"al_sha.bmd", "Hylian Shield"},
    {"al_shb.bmd", "Ordon Shield"},
    {"al_shc.bmd", "Wooden Shield"},
};

bool skins_ships_equipment_file(const char* name, const char* file);

void skins_equipment_list(int index, std::vector<std::string>& has,
    std::vector<std::string>& missing) {
    has.clear();
    missing.clear();
    if (!s_scanned) rescan();
    if (index < 0 || index >= static_cast<int>(s_skins.size())) return;
    const std::filesystem::path dir = std::filesystem::u8path(s_skins[index].path) / "equipment";
    std::error_code ec;
    const bool haveDir = is_directory_ci(dir, ec) && !ec;

    auto have_file = [&](const char* file) {
        return skins_ships_equipment_file(s_skins[index].name.c_str(), file);
    };

    auto already = [](const std::vector<std::string>& list, const std::string& label) {
        for (const std::string& item : list) {
            if (item == label) return true;
        }
        return false;
    };
    for (const EquipName& known : kEquipNames) {
        const std::string label = known.label;
        if (already(has, label) || already(missing, label)) continue;
        if (have_file(known.file)) has.push_back(label);
        else missing.push_back(label);
    }

    int others = 0;
    if (haveDir) {
        for (const auto& entry : std::filesystem::directory_iterator(path_ci(dir), ec)) {
            if (ec) break;
            if (!entry.is_regular_file()) continue;
            const std::string name = path_text(entry.path().filename());
            bool named = false;
            for (const EquipName& known : kEquipNames) {
                if (name == known.file) named = true;
            }
            if (!named) ++others;
        }
    }
    if (others > 0) {
        has.push_back(std::to_string(others) +
                      (others == 1 ? " other item" : " other items"));
    }
}

void skins_outfit_list(int index, std::vector<std::string>& out) {
    out.clear();
    if (!s_scanned) rescan();
    if (index < 0 || index >= static_cast<int>(s_skins.size())) return;
    static const char* const kOutfitName[kSkinOutfitCount] = {
        "Hero's clothes", "Ordon clothes", "Zora armor", "Magic armor", "Wolf"};
    for (int o = 0; o < kSkinOutfitCount; ++o) {
        bool anyPart = false;
        for (int i = 0; i < kSkinPartCount; ++i) anyPart = anyPart || s_skins[index].has[o][i];
        if (anyPart) out.push_back(kOutfitName[o]);
    }
}

std::string skins_equipment_text(int index) {
    if (!s_scanned) rescan();
    if (index < 0 || index >= static_cast<int>(s_skins.size())) return "";
    const std::filesystem::path dir = std::filesystem::u8path(s_skins[index].path) / "equipment";
    std::error_code ec;
    if (!is_directory_ci(dir, ec) || ec) return "";
    std::string out;
    int extra = 0;
    for (const auto& entry : std::filesystem::directory_iterator(path_ci(dir), ec)) {
        if (ec) break;
        if (!entry.is_regular_file()) continue;
        const std::string name = path_text(entry.path().filename());
        const char* label = nullptr;
        for (const EquipName& known : kEquipNames) {
            if (name == known.file) label = known.label;
        }
        if (label == nullptr) {
            ++extra;
            continue;
        }
        if (!out.empty()) out += ", ";
        out += label;
    }
    if (out.empty() && extra == 0) return "";
    if (extra > 0) {
        if (!out.empty()) out += ", ";
        out += "and " + std::to_string(extra) + " more";
    }
    return out;
}

std::string skins_author_text(int index) {
    if (!s_scanned) rescan();
    if (index < 0 || index >= static_cast<int>(s_skins.size())) return "";
    const std::string& author = s_skins[index].author;
    return author.empty() ? std::string() : "By " + author;
}

std::string skins_own_words(int index) {
    if (!s_scanned) rescan();
    if (index < 0 || index >= static_cast<int>(s_skins.size())) return "";
    return s_skins[index].about;
}

std::string skins_parts_text(int index) {
    if (!s_scanned) rescan();
    if (index < 0 || index >= static_cast<int>(s_skins.size())) return "";
    static const char* const kOutfitName[kSkinOutfitCount] = {
        "hero's clothes", "Ordon", "Zora", "magic armor", "wolf"};
    std::string out;
    for (int o = 0; o < kSkinOutfitCount; ++o) {
        bool anyPart = false;
        for (int i = 0; i < kSkinPartCount; ++i) anyPart = anyPart || s_skins[index].has[o][i];
        if (!anyPart) continue;
        if (!out.empty()) out += ", ";
        out += kOutfitName[o];
    }
    return out.empty() ? "nothing usable" : out;
}

bool skins_can_open_folder() {
    return kCanOpenFolder;
}

void skins_open_folder() {
    if (!kCanOpenFolder) return;
#if MM_HAS_FILE_MANAGER
    const std::string dir = skins_folder_path();
    if (dir.empty()) return;
#if defined(_WIN32)

    const std::wstring wide = L"explorer \"" + std::filesystem::u8path(dir).wstring() + L"\"";
    _wsystem(wide.c_str());
#elif defined(__APPLE__)
    const std::string command = "open \"" + dir + "\"";
    std::system(command.c_str());
#else
    const std::string command = "xdg-open \"" + dir + "\" &";
    std::system(command.c_str());
#endif
#endif
}

std::string skins_folder_path() {
    std::filesystem::path dir;
    if (!models_dir(dir)) return "";
    return path_text(dir);
}

const char* skins_slot_label(int slot) {
    if (slot < 0 || slot >= kSkinChoiceCount) return "";
    return kSlotLabel[slot];
}

std::string skins_local_slot(int slot) {
    if (slot < 0 || slot >= kSkinChoiceCount) return "";
    return cfg_string(s_slotVar[slot], "");
}

std::string preset_value(const char* name, int) {
    return name != nullptr ? name : "";
}

bool skins_all_same(const char* name) {
    for (int i = 0; i < kSkinChoiceCount; ++i) {

        if (i >= kSkinChoiceFirstItem) {
            if (!skins_local_slot(i).empty()) return false;
            continue;
        }
        if (skins_local_slot(i) != preset_value(name, i)) return false;
    }
    return true;
}

void after_choice_change() {
    forget_failures();
    local_skin_rebuild_link();
    colors_invalidate_self();
}

void skins_set_local_slot(int slot, const char* name) {
    if (slot < 0 || slot >= kSkinChoiceCount || s_slotVar[slot] == 0 || svc_config == nullptr) {
        return;
    }
    svc_config->set_string(mod_ctx, s_slotVar[slot], name != nullptr ? name : "");
    if (slot < kSkinOutfitCount) skins_clear_part_choices(slot);
    after_choice_change();
}

void skins_set_local_all(const char* name) {
    if (svc_config == nullptr) return;
    skins_clear_part_choices(-1);
    for (int i = 0; i < kSkinChoiceCount; ++i) {
        if (s_slotVar[i] == 0) continue;

        const bool piece = i >= kSkinChoiceFirstItem;
        const std::string value = preset_value(name, i);
        svc_config->set_string(mod_ctx, s_slotVar[i], (piece || name == nullptr) ? "" : value.c_str());
    }
    after_choice_change();
}

int skins_slot_for_outfit(int outfit) {
    switch (outfit) {
    case kSkinOutfitOrdon: return kSkinChoiceOrdon;
    case kSkinOutfitZora: return kSkinChoiceZora;
    case kSkinOutfitMagic: return kSkinChoiceMagic;
    case kSkinOutfitWolf: return kSkinChoiceWolf;
    default: return kSkinChoiceHero;
    }
}

J3DModelData* part_data(const char* name, int outfit, int part, bool forLink);

size_t skins_free_unused_parts(size_t want) {
    const auto now = std::chrono::steady_clock::now();
    std::vector<size_t> order;
    for (size_t i = 0; i < s_loadedParts.size(); ++i) order.push_back(i);
    std::sort(order.begin(), order.end(),
        [](size_t a, size_t b) { return s_loadedParts[a].lastAsked < s_loadedParts[b].lastAsked; });
    std::vector<bool> drop(s_loadedParts.size(), false);
    size_t freed = 0;
    int count = 0;
    for (size_t i : order) {
        if (freed >= want) break;
        LoadedPart& p = s_loadedParts[i];
        if (p.failed || p.data == nullptr) continue;
        if (now - p.lastAsked < std::chrono::seconds(5)) continue;
        if (models_part_in_use(p.data)) continue;
        if (p.forLink) {
            if (!models_link_settled()) continue;
            // Parts of the outfit being worn are protected. Parts of other outfits are not in use
            // right now and can be given back to make room; they reload when that outfit is worn.
            if (p.outfit == local_skin_outfit() && skins_part_skin(p.outfit, p.part) == p.skin) {
                continue;
            }
        }
        const size_t bytes = models_free_part(p.data);
        if (bytes == 0) continue;
        freed += bytes;
        ++count;
        drop[i] = true;
    }
    for (size_t i = s_loadedParts.size(); i-- > 0;) {
        if (drop[i]) s_loadedParts.erase(s_loadedParts.begin() + static_cast<std::ptrdiff_t>(i));
    }
    if (count > 0) mm_log::info("model_manager: [SKIN] gave back {} unused part(s), {} KB", count, freed / 1024);
    return freed;
}

J3DModelData* skins_part_data(const char* name, int outfit, int part) {
    return part_data(name, outfit, part, false);
}

J3DModelData* part_data(const char* name, int outfit, int part, bool forLink) {
    if (part < 0 || part >= kSkinPartCount) return nullptr;
    if (outfit < 0 || outfit >= kSkinOutfitCount) return nullptr;
    const Skin* skin = find(name);

    if (skin == nullptr || !skin->has[outfit][part]) return nullptr;

    int priorAttempts = 0;
    for (size_t i = 0; i < s_loadedParts.size(); ++i) {
        LoadedPart& loaded = s_loadedParts[i];
        if (loaded.part != part || loaded.outfit != outfit || loaded.skin != skin->name ||
            loaded.forLink != forLink) {
            continue;
        }
        if (loaded.failed) {
            if (!(retry_due(loaded) || (s_retryNow && loaded.transient))) return nullptr;
            priorAttempts = loaded.attempts;
            s_loadedParts.erase(s_loadedParts.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
        loaded.lastAsked = std::chrono::steady_clock::now();
        return loaded.data;
    }

    const std::filesystem::path dir = kOutfitDir[outfit][0] == '\0'
                                          ? std::filesystem::u8path(skin->path)
                                          : std::filesystem::u8path(skin->path) / kOutfitDir[outfit];
    const std::string file = path_text((dir / kPartFile[part]));
    LoadedPart loaded;
    loaded.skin = skin->name;
    loaded.outfit = outfit;
    loaded.part = part;
    loaded.forLink = forLink;
    loaded.attempts = priorAttempts;

    loaded.data = loadBmdDataForLink(file.c_str());
    if (loaded.data == nullptr) loaded.data = loadBmdDataFromFile(file.c_str());
    loaded.lastAsked = std::chrono::steady_clock::now();
    if (loaded.data == nullptr) {
        const bool transient = models_last_load_no_room();
        note_failure(loaded, transient);
        if (transient) {
            mm_log::warn("model_manager: [SKIN] '{}' {} not loaded: not enough memory right now "
                           "(attempt {}), using the game part and retrying",
                skin->name, kPartFile[part], loaded.attempts);
        } else {
            mm_log::warn("model_manager: [SKIN] '{}' {} could not be loaded (permanent, see the lines above), "
                           "using the game part",
                skin->name, kPartFile[part]);
        }
        s_loadedParts.push_back(loaded);
        return nullptr;
    }
    if (priorAttempts > 0) {
        mm_log::info("model_manager: [SKIN] '{}' {} loaded after {} earlier attempt(s)", skin->name,
            kPartFile[part], priorAttempts);
    }
    s_loadedParts.push_back(loaded);
    return loaded.data;
}

J3DModelData* skins_local_cutscene_data(const char* file) {
    const std::string mine = skins_local_slot(skins_slot_for_outfit(local_skin_outfit()));
    if (mine.empty() || file == nullptr || file[0] == '\0') return nullptr;
    const Skin* skin = find(mine.c_str());
    if (skin == nullptr) return nullptr;

    int priorAttempts = 0;
    for (size_t i = 0; i < s_loadedCutscenes.size(); ++i) {
        const LoadedCutscene& loaded = s_loadedCutscenes[i];
        if (loaded.skin != skin->name || loaded.file != file) continue;
        if (loaded.failed && (retry_due(loaded) || (s_retryNow && loaded.transient))) {
            priorAttempts = loaded.attempts;
            s_loadedCutscenes.erase(s_loadedCutscenes.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
        return loaded.failed ? nullptr : loaded.data;
    }
    const std::filesystem::path path =
        std::filesystem::u8path(skin->path) / "cutscene" / file;
    std::error_code ec;
    LoadedCutscene loaded;
    loaded.skin = skin->name;
    loaded.file = file;
    loaded.attempts = priorAttempts;
    bool existed = false;
    if (exists_ci(path, ec) && !ec) {
        existed = true;
        loaded.data = loadBmdDataFromFile(path_text(path).c_str());
    }
    if (loaded.data == nullptr) {
        const bool transient = existed && models_last_load_no_room();
        note_failure(loaded, transient);
        if (existed) {
            mm_log::warn("model_manager: [SKIN] cutscene part '{}/{}' not loaded ({})", skin->name, file,
                transient ? "not enough memory, will retry" : "permanent");
        }
    }
    s_loadedCutscenes.push_back(loaded);
    return loaded.data;
}

bool skins_local_disabled() {
    return cfg_bool(s_noLocalSkinVar, false);
}

J3DModelData* skins_local_part_data(int outfit, int part) {
    if (skins_local_disabled()) return nullptr;
    const std::string mine = skins_part_skin(outfit, part);
    if (mine.empty()) return nullptr;
    return part_data(mine.c_str(), outfit, part, true);
}

J3DModelData* equipment_data(const char* name, const char* file, bool forLink);

J3DModelData* skins_equipment_data(const char* name, const char* file) {
    return equipment_data(name, file, false);
}

J3DModelData* equipment_data(const char* name, const char* file, bool forLink) {
    if (file == nullptr || file[0] == '\0') return nullptr;
    const Skin* skin = find(name);
    if (skin == nullptr) return nullptr;
    const std::string key =
        std::string(skin->name) + (forLink ? "/equipment-link/" : "/equipment/") + file;
    int priorAttempts = 0;
    for (size_t i = 0; i < s_loadedCutscenes.size(); ++i) {
        const LoadedCutscene& loaded = s_loadedCutscenes[i];
        if (loaded.skin != key) continue;
        if (loaded.failed && (retry_due(loaded) || (s_retryNow && loaded.transient))) {
            priorAttempts = loaded.attempts;
            s_loadedCutscenes.erase(s_loadedCutscenes.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
        return loaded.failed ? nullptr : loaded.data;
    }
    std::filesystem::path path = std::filesystem::u8path(skin->path) / "equipment" / file;
    std::error_code ec;
    LoadedCutscene loaded;
    loaded.skin = key;
    loaded.attempts = priorAttempts;
    bool existed = false;
    if (exists_ci(path, ec) && !ec) {
        existed = true;
        loaded.data = loadBmdDataForLink(path_text(path).c_str());
        if (loaded.data == nullptr) loaded.data = loadBmdDataFromFile(path_text(path).c_str());
    }
    if (loaded.data == nullptr) {
        const bool transient = existed && models_last_load_no_room();
        note_failure(loaded, transient);
        if (existed) {
            mm_log::warn("model_manager: [SKIN] equipment '{}/{}' not loaded ({})", skin->name, file,
                transient ? "not enough memory, will retry" : "permanent");
        }
    }
    s_loadedCutscenes.push_back(loaded);
    return loaded.data;
}

bool skins_ships_equipment_file(const char* name, const char* file) {
    if (!s_scanned) rescan();
    const Skin* skin = find(name);
    if (skin == nullptr || file == nullptr) return false;
    std::error_code ec;
    const std::filesystem::path root(skin->path);
    if (exists_ci(root / "equipment" / file, ec) && !ec) return true;
    for (int o = 0; o < kSkinOutfitCount; ++o) {
        const std::filesystem::path dir =
            (kOutfitDir[o][0] == '\0') ? root : root / kOutfitDir[o];
        if (exists_ci(dir / file, ec) && !ec) return true;
    }
    return false;
}

struct AramFile {
    uint16_t index;
    const char* file;
    int slot;
};
const AramFile kAramFiles[] = {
    {0x310, "al_bottle.bmd", kSkinChoiceBottle},
    {0x31C, "o_gd_hk.bmd", kSkinChoiceBottle},
    {0x31D, "o_gd_nv.bmd", kSkinChoiceBottle},
    {0x31E, "o_gd_worm.bmd", kSkinChoiceBottle},
    {0x311, "al_ib.bmd", kSkinChoiceBallAndChain},
    {0x314, "al_bow.bmd", kSkinChoiceBow},
    {0x315, "al_crod.bmd", kSkinChoiceDominionRod},
    {0x316, "al_hs.bmd", kSkinChoiceHookshot},
    {0x317, "al_hs_kusari.bmd", kSkinChoiceHookshot},
    {0x318, "al_hs_tip.bmd", kSkinChoiceHookshot},
    {0x319, "al_pachi.bmd", kSkinChoiceSlingshot},
};

const char* skins_aram_file_for_index(uint16_t index) {
    for (const AramFile& entry : kAramFiles) {
        if (entry.index == index) return entry.file;
    }
    return nullptr;
}

J3DModelData* skins_local_aram_data(uint16_t index) {
    for (const AramFile& entry : kAramFiles) {
        if (entry.index != index) continue;
        std::string mine = skins_local_slot(entry.slot);
        if (mine.empty()) mine = skins_local_slot(kSkinChoiceEquipment);
        if (mine.empty()) return nullptr;
        return skins_equipment_data(mine.c_str(), entry.file);
    }
    return nullptr;
}

int skins_slot_for_equipment_file(const char* file) {
    if (file == nullptr) return kSkinChoiceEquipment;
    for (const EquipSlotFile& entry : kEquipSlotFiles) {
        if (std::strcmp(entry.file, file) == 0) return entry.slot;
    }

    for (const AramFile& entry : kAramFiles) {
        if (std::strcmp(entry.file, file) == 0) return entry.slot;
    }
    return kSkinChoiceEquipment;
}

J3DModelData* skins_local_equipment_data(const char* file) {
    if (file == nullptr || file[0] == '\0') return nullptr;

    if (std::strcmp(file, "footmark.bmd") == 0) {
        const std::string worn = skins_local_slot(skins_slot_for_outfit(local_skin_outfit()));
        return worn.empty() ? nullptr : equipment_data(worn.c_str(), file, true);
    }

    const int slot = skins_slot_for_equipment_file(file);
    std::string mine = skins_local_slot(slot);
    if (mine.empty() && slot != kSkinChoiceEquipment) {
        mine = skins_local_slot(kSkinChoiceEquipment);
    }
    if (mine.empty()) return nullptr;
    return equipment_data(mine.c_str(), file, true);
}

bool skins_covers_outfit(const char* name, int outfit) {
    if (name == nullptr || name[0] == '\0') return true;
    if (outfit < 0 || outfit >= kSkinOutfitCount) return true;
    const Skin* skin = find(name);
    if (skin == nullptr) return true;
    for (int part = 0; part < kSkinPartCount; ++part) {
        if (skin->has[outfit][part]) return true;
    }
    return false;
}

bool skins_covers_slot(const char* name, int slot) {
    if (name == nullptr || name[0] == '\0') return true;
    const Skin* skin = find(name);
    if (skin == nullptr) return true;
    switch (slot) {
    case kSkinChoiceEquipment: return skin->hasEquipment;
    case kSkinChoiceCutscenes: return skin->hasCutscenes;
    case kSkinChoiceVoice: return false;
    default: break;
    }

    if (slot >= kSkinChoiceFirstItem) {
        for (const EquipSlotFile& entry : kEquipSlotFiles) {
            if (entry.slot != slot) continue;
            if (skins_ships_equipment_file(name, entry.file)) return true;
        }

        for (const AramFile& entry : kAramFiles) {
            if (entry.slot != slot) continue;
            if (skins_ships_equipment_file(name, entry.file)) return true;
        }
        return false;
    }
    for (int outfit = 0; outfit < kSkinOutfitCount; ++outfit) {
        if (skins_slot_for_outfit(outfit) == slot) return skins_covers_outfit(name, outfit);
    }
    return true;
}

std::string slot_missing_text(int slot) {
    if (slot == kSkinChoiceWolf) return "This model does not have a wolf.";
    std::string what = skins_slot_label(slot);
    if (!what.empty()) what[0] = static_cast<char>(std::tolower(what[0]));
    return "This model does not have " + what + ".";
}

void skins_warn_update(int outfit) {

    static int s_lastOutfit = -1;
    static std::string s_lastName;
    if (outfit < 0 || outfit >= kSkinOutfitCount) return;
    const std::string name = skins_local_slot(skins_slot_for_outfit(outfit));
    if (outfit == s_lastOutfit && name == s_lastName) return;
    s_lastOutfit = outfit;
    s_lastName = name;

    if (name.empty() || skins_covers_outfit(name.c_str(), outfit)) return;

    const Skin* skin = find(name.c_str());
    const std::string title = skin != nullptr && !skin->title.empty() ? skin->title : name;
    mm_toast(title.c_str(), slot_missing_text(skins_slot_for_outfit(outfit)).c_str());
}

uint32_t skins_heap_margin_bytes() {
    int64_t mb = cfg_int(s_marginVar, 0);
    if (mb < 0) mb = 0;
    if (mb > 16) mb = 16;
    return static_cast<uint32_t>(mb) * 1024u * 1024u;
}

// Called about once a second while Link exists: retries parts of the worn outfit that failed only
// for lack of memory, and rebuilds Link when one of them finally loads.
void skins_retry_tick(bool sceneChanged) {
    if (sceneChanged) s_retryNow = true;

    const int outfit = local_skin_outfit();
    bool anyPending = false;
    for (const LoadedPart& p : s_loadedParts) {
        if (p.failed && p.transient && p.forLink && p.outfit == outfit && p.skin == skins_part_skin(outfit, p.part)) {
            anyPending = true;
        }
    }
    if (!anyPending) {
        s_retryNow = false;
        return;
    }

    bool gotNew = false;
    for (int part = 0; part <= kSkinPartHands; ++part) {
        const std::string mine = skins_part_skin(outfit, part);
        if (mine.empty()) continue;
        bool wasFailed = false;
        for (const LoadedPart& p : s_loadedParts) {
            if (p.forLink && p.outfit == outfit && p.part == part && p.skin == mine && p.failed && p.transient) {
                wasFailed = true;
            }
        }
        if (!wasFailed) continue;
        if (part_data(mine.c_str(), outfit, part, true) != nullptr) gotNew = true;
    }
    s_retryNow = false;
    if (gotNew) {
        mm_log::info("model_manager: [SKIN] a part that was waiting for memory is ready, rebuilding Link");
        local_skin_rebuild_link();
    }
}

bool skins_choice_available() {
    return svc_config != nullptr && s_slotVar[kSkinChoiceHero] != 0;
}

bool skins_use_system_heap() {
    return cfg_bool(s_sysHeapVar, true);
}

// ---- per-part choices ---------------------------------------------------------------------------

std::string skins_part_choice(int outfit, int part) {
    if (outfit < 0 || outfit >= kSkinOutfitCount || part < 0 || part >= kMixParts) return "";
    return cfg_string(s_partVar[outfit][part], "");
}

// The model that actually supplies this part: its own choice, else the model chosen for the outfit.
std::string skins_part_skin(int outfit, int part) {
    const std::string own = skins_part_choice(outfit, part);
    if (!own.empty()) return own;
    return skins_local_slot(skins_slot_for_outfit(outfit));
}

void skins_set_part_choice(int outfit, int part, const char* name) {
    if (outfit < 0 || outfit >= kSkinOutfitCount || part < 0 || part >= kMixParts) return;
    if (s_partVar[outfit][part] == 0 || svc_config == nullptr) return;
    svc_config->set_string(mod_ctx, s_partVar[outfit][part], name != nullptr ? name : "");
    after_choice_change();
}

bool skins_covers_part(const char* name, int outfit, int part) {
    const Skin* skin = find(name);
    return skin != nullptr && outfit >= 0 && outfit < kSkinOutfitCount && part >= 0 && part < kSkinPartCount &&
           skin->has[outfit][part];
}

void skins_clear_part_choices(int outfit) {
    if (svc_config == nullptr) return;
    for (int o = 0; o < kSkinOutfitCount; ++o) {
        if (outfit >= 0 && o != outfit) continue;
        for (int p = 0; p < kMixParts; ++p) {
            if (s_partVar[o][p] != 0) svc_config->set_string(mod_ctx, s_partVar[o][p], "");
        }
    }
}

ConfigVarHandle skins_margin_var() {
    return s_marginVar;
}

ConfigVarHandle skins_system_heap_var() {
    return s_sysHeapVar;
}
