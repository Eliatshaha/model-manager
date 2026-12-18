#pragma once
// Model Manager - shared declarations (trimmed from Crests of Courage's mod.hpp; MIT).

#include "util.hpp"

#include "mods/svc/config.h"
#include "mods/svc/ui.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class J3DModel;
class J3DModelData;

enum SkinOutfit {
    kSkinOutfitHero = 0,
    kSkinOutfitOrdon,
    kSkinOutfitZora,
    kSkinOutfitMagic,
    kSkinOutfitWolf,
    kSkinOutfitCount,
};

const size_t kSkinNameMax = 32;

enum SkinChoiceSlot {
    kSkinChoiceHero = 0,
    kSkinChoiceOrdon,
    kSkinChoiceZora,
    kSkinChoiceMagic,
    kSkinChoiceWolf,
    kSkinChoiceEquipment,
    kSkinChoiceCutscenes,
    kSkinChoiceVoice,

    kSkinChoiceWoodSword,
    kSkinChoiceOrdonSword,
    kSkinChoiceMasterSword,
    kSkinChoiceHylianShield,
    kSkinChoiceOrdonShield,
    kSkinChoiceHookshot,
    kSkinChoiceBoomerang,
    kSkinChoiceBombs,
    kSkinChoiceBow,
    kSkinChoiceSlingshot,
    kSkinChoiceBallAndChain,
    kSkinChoiceSpinner,

    kSkinChoiceDominionRod,
    kSkinChoiceBottle,
    kSkinChoiceCount,

    kSkinChoiceFirstItem = kSkinChoiceWoodSword,
};

struct SkinChoices {
    char name[kSkinChoiceCount][kSkinNameMax];
    uint32_t hash[kSkinChoiceCount];
};

enum SkinPart {
    kSkinPartBody = 0,
    kSkinPartFace,
    kSkinPartHead,
    kSkinPartHands,
    kSkinPartSword,
    kSkinPartShield,
    kSkinPartCount,
};

void skins_init();
void skins_refresh();
int skins_count();
bool skins_hidden(int index);
const char* skins_name(int index);
std::string skins_parts_text(int index);

std::string skins_title(int index);
std::string skins_about_text(int index);

std::string skins_author_text(int index);
std::string skins_own_words(int index);

std::string skins_equipment_text(int index);

void skins_equipment_list(int index, std::vector<std::string>& has,
    std::vector<std::string>& missing);
void skins_outfit_list(int index, std::vector<std::string>& out);

std::string skins_folder_path();

const char* const kCoopShippedModelsVersion = "4";

void skins_cycle_update();

void skins_outfit_cycle_update();

bool skins_local_disabled();

void icons_update();
void icons_shutdown();
void skins_open_folder();

bool skins_can_open_folder();

bool skins_covers_outfit(const char* name, int outfit);

bool skins_covers_slot(const char* name, int slot);

int skins_slot_for_equipment_file(const char* file);
class J3DModelData;

const char* skins_aram_file_for_index(uint16_t index);
J3DModelData* skins_local_aram_data(uint16_t index);

void skins_warn_update(int outfit);

std::string skins_local_slot(int slot);

size_t skins_free_unused_parts(size_t want);
bool models_part_in_use(J3DModelData* data);
bool models_link_settled();
size_t models_free_part(J3DModelData* data);
void skins_set_local_slot(int slot, const char* name);
void skins_local_choices(SkinChoices* out);

void skins_set_local_all(const char* name);

bool skins_all_same(const char* name);

const char* skins_slot_label(int slot);

ConfigVarHandle skins_files_var();
void skins_files_changed();

const char* const kCoopShippedModelsVersion = "none";  // Model Manager ships no models

// ---- compat layer (mm_compat.cpp): things Crests of Courage had elsewhere ----
void coop_toast(const char* title, const char* body);
void colors_invalidate_self();
void coop_debug_force_transform();
std::string coop_mem_status();
class JKRHeap* private_arc_heap_peek();
bool skins_have(const char* name, uint32_t hash);

J3DModel* skins_part_model(const char* name, int outfit, int part, float scale);

class J3DModelData;
J3DModelData* skins_equipment_data(const char* name, const char* file);
J3DModelData* skins_local_equipment_data(const char* file);

int skins_slot_for_outfit(int outfit);
class J3DModelData;
J3DModelData* skins_part_data(const char* name, int outfit, int part);

J3DModelData* skins_local_part_data(int outfit, int part);

J3DModelData* skins_local_cutscene_data(const char* file);

int local_skin_outfit();
void local_skin_rebuild_link();
void local_skin_suppress(bool suppress);
bool coop_local_models_unsafe();
void skins_retry_tick(bool sceneChanged);
bool skins_choice_available();
void skins_retry_tick(bool sceneChanged);
void mm_local_init();
void mm_local_update();
