#pragma once

#include "mods/api.h"

#include "m_Do/m_Do_ext.h"



J3DModelData* loadBmdDataFromFile(const char* path);

J3DModelData* loadBmdDataForLink(const char* path);


void models_reset_for_game(J3DModelData* data, const char* what);

void models_note_worn(J3DModelData* const* worn, int count);

bool models_is_skin(J3DModelData* data);

void models_link_rebuilding();



void models_warp_guard_init();





// True when the last failed load was only a lack of memory (worth retrying later).
bool models_last_load_no_room();
// Memory safety margin (bytes) required on top of a part's own need. Configurable.
uint32_t skins_heap_margin_bytes();
// Whether parts may be loaded into the (usually mostly empty) system heap.
bool skins_use_system_heap();

// Models for held equipment (sword, sheath, shield) built from custom model data.
J3DModel* mm_create_model(J3DModelData* data);
void mm_free_model(J3DModel* model);
