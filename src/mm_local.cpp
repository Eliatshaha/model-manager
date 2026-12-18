// Model Manager - local Link substitution: the hooks that hand Link our models instead of the
// game's, plus the per-frame upkeep. Ported from Crests of Courage's puppet.cpp / features.cpp (MIT),
// with all multiplayer code removed.
//
// Not ported yet: live swapping of sword/shield/held items while the game is running without a
// reload (CoC's local_skin_rebuild_equipment). Equipment models are applied when the game loads them.

#include "mm.hpp"
#include "models.hpp"
#include "print.hpp"

#include "mods/service.hpp"
#include "mods/svc/hook.hpp"
#include "mods/svc/log.hpp"

#include "JSystem/J3DGraphAnimator/J3DJoint.h"
#include "JSystem/J3DGraphBase/J3DMaterial.h"
#include "d/actor/d_a_alink.h"
#include "d/d_com_inf_game.h"
#include "d/d_item_data.h"
#include "d/d_resorce.h"
#include "m_Do/m_Do_ext.h"
#include "res/Object/Wmdl.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#if defined(_MSC_VER)
DEFINE_HOOK_SYMBOL("??1daAlink_c@@UEAA@XZ", void(daAlink_c*), MmAlinkDtorHook);
#else
DEFINE_HOOK_SYMBOL("_ZN9daAlink_cD1Ev", void(daAlink_c*), MmAlinkDtorHook);
#endif

DEFINE_HOOK((static_cast<void* (*)(const char*, const char*, dRes_info_c*, int)>(
                &dRes_control_c::getRes)),
    LocalSkinResByNameHook);

DEFINE_HOOK_SYMBOL("daAlink_c::loadAramBmd", J3DModelData*(daAlink_c*, u16, u32), LocalAramBmdHook);

DEFINE_HOOK((static_cast<void* (*)(const char*, s32, dRes_info_c*, int)>(&dRes_control_c::getRes)),
    LocalSkinResByIndexHook);

namespace {

const int kMaxJoints = 128;
bool s_suppress = false;  // while true the hooks leave the game's own models alone

struct LinkFile {
    const char* arc;
    const char* file;
    int outfit;
    int part;
};
const LinkFile kLinkFiles[] = {
    {"Kmdl", "al.bmd", kSkinOutfitHero, kSkinPartBody},
    {"Kmdl", "al_face.bmd", kSkinOutfitHero, kSkinPartFace},
    {"Kmdl", "al_head.bmd", kSkinOutfitHero, kSkinPartHead},
    {"Kmdl", "al_hands.bmd", kSkinOutfitHero, kSkinPartHands},
    {"Bmdl", "bl.bmd", kSkinOutfitOrdon, kSkinPartBody},
    {"Bmdl", "al_face.bmd", kSkinOutfitOrdon, kSkinPartFace},
    {"Bmdl", "bl_head.bmd", kSkinOutfitOrdon, kSkinPartHead},
    {"Bmdl", "bl_hands.bmd", kSkinOutfitOrdon, kSkinPartHands},
    {"Zmdl", "zl.bmd", kSkinOutfitZora, kSkinPartBody},
    {"Zmdl", "zl_face.bmd", kSkinOutfitZora, kSkinPartFace},
    {"Zmdl", "zl_head.bmd", kSkinOutfitZora, kSkinPartHead},
    {"Zmdl", "al_hands.bmd", kSkinOutfitZora, kSkinPartHands},
    {"Mmdl", "ml.bmd", kSkinOutfitMagic, kSkinPartBody},
    {"Mmdl", "al_face.bmd", kSkinOutfitMagic, kSkinPartFace},
    {"Mmdl", "ml_head.bmd", kSkinOutfitMagic, kSkinPartHead},
    {"Mmdl", "al_hands.bmd", kSkinOutfitMagic, kSkinPartHands},
};

bool skin_data_looks_sane(J3DModelData* data) {
    if (data == nullptr) return false;
    const u16 joints = data->getJointNum();
    if (joints == 0 || joints > kMaxJoints) return false;
    if (data->getJointNodePointer(0) == nullptr) return false;
    return true;
}

// A refusal is logged once per distinct reason, not once per lookup.
void log_refusal_once(const std::string& key, const std::string& message) {
    static std::vector<std::string> s_seen;
    for (const std::string& k : s_seen) {
        if (k == key) return;
    }
    if (s_seen.size() < 256) s_seen.push_back(key);
    coop_log::warn("{}", message);
}

bool skin_fits_counts(J3DModelData* mine, u16 refJoints, u16 refMats, const char* what) {
    if (mine == nullptr) return false;
    const u16 myJoints = mine->getJointNum();
    const u16 myMats = mine->getMaterialNum();
    if (myJoints == refJoints && myMats == refMats) return true;
    const std::string w = what != nullptr ? what : "?";
    log_refusal_once(w + "/" + std::to_string(myJoints) + "/" + std::to_string(myMats),
        "model_manager: [SKIN] '" + w + "' rejected: joints " + std::to_string(myJoints) + "/" +
            std::to_string(refJoints) + ", materials " + std::to_string(myMats) + "/" +
            std::to_string(refMats) + " (yours/game). Using the game model.");
    return false;
}

bool skin_fits_original(J3DModelData* mine, J3DModelData* theirs, const char* what) {
    if (mine == nullptr || theirs == nullptr) return false;
    return skin_fits_counts(mine, theirs->getJointNum(), theirs->getMaterialNum(), what);
}

J3DModelData* guard_skin_data(J3DModelData* data, const char* what) {
    if (data == nullptr) return nullptr;
    if (skin_data_looks_sane(data)) return data;
    log_refusal_once(std::string("bad/") + (what != nullptr ? what : "?"),
        std::string("model_manager: [SKIN] '") + (what != nullptr ? what : "?") +
            "' is not a valid model, using the game model");
    return nullptr;
}

struct AramOriginal {
    u16 index = 0xFFFF;
    u16 joints = 0;
    u16 mats = 0;
};
AramOriginal s_aramOriginals[16];

void remember_aram_original(u16 index, J3DModelData* data) {
    if (data == nullptr) return;
    for (AramOriginal& slot : s_aramOriginals) {
        if (slot.index == index) return;
        if (slot.index != 0xFFFF) continue;
        slot.index = index;
        slot.joints = data->getJointNum();
        slot.mats = data->getMaterialNum();
        return;
    }
}

bool aram_original(u16 index, u16& joints, u16& mats) {
    for (const AramOriginal& slot : s_aramOriginals) {
        if (slot.index != index) continue;
        joints = slot.joints;
        mats = slot.mats;
        return true;
    }
    return false;
}

J3DModelData* local_skin_for(const char* arcName, const char* resName) {
    if (s_suppress || arcName == nullptr || resName == nullptr) return nullptr;
    for (const LinkFile& f : kLinkFiles) {
        if (std::strcmp(f.arc, arcName) != 0 || std::strcmp(f.file, resName) != 0) continue;
        return guard_skin_data(skins_local_part_data(f.outfit, f.part), resName);
    }

    if (std::strncmp(arcName, "Demo", 4) == 0) {
        return guard_skin_data(skins_local_cutscene_data(resName), resName);
    }

    static const char* const kEquipmentArcs[] = {"Alink", "AlAnm", "HyShd", "SWShd", "CWShd", "MstrSword"};
    for (const char* arc : kEquipmentArcs) {
        if (std::strcmp(arc, arcName) != 0) continue;
        return guard_skin_data(skins_local_equipment_data(resName), resName);
    }
    return nullptr;
}

// If the body lost its animation (a model swap can leave Link in a T-pose), hook it up again.
void repair_skin_tpose() {
    daAlink_c* me = daAlink_getAlinkActorClass();
    if (me == nullptr || me->mpLinkModel == nullptr || me->mpLinkFaceModel == nullptr ||
        me->mpLinkHatModel == nullptr || me->field_0x1f20 == nullptr) {
        return;
    }
    if (dComIfGp_event_runCheck() || dComIfGp_isEnableNextStage() || me->mClothesChangeWaitTimer != 0 ||
        me->mShieldChangeWaitTimer != 0 || me->checkNoResetFlg2(daPy_py_c::FLG2_STATUS_WINDOW_DRAW)) {
        return;
    }
    J3DModelData* body = me->mpLinkModel->getModelData();
    if (!models_is_skin(body) || body->getJointNum() < 17) return;
    if (body->getJointNodePointer(0)->getMtxCalc() == static_cast<J3DMtxCalc*>(me->field_0x1f20)) return;
    static int s_logged = 0;
    if (s_logged++ < 10) {
        coop_log::info("model_manager: [SKIN-ANM] body lost its animation in {:.8}, hooked again ({})",
            dComIfGp_getStartStageName(), me->checkWolf() ? "wolf" : "human");
    }
    if (me->checkWolf()) {
        me->changeModelDataDirectWolf(0);
    } else {
        me->changeModelDataDirect(0);
    }
}

}  // namespace

int local_skin_outfit() {
    daAlink_c* alink = daAlink_getAlinkActorClass();
    if (alink == nullptr) return kSkinOutfitHero;
    if (alink->checkWolf()) return kSkinOutfitWolf;
    const u8 clothes = dComIfGs_getSelectEquipClothes();
    if (clothes == dItemNo_WEAR_CASUAL_e) return kSkinOutfitOrdon;
    if (clothes == dItemNo_WEAR_ZORA_e) return kSkinOutfitZora;
    if (clothes == dItemNo_ARMOR_e) return kSkinOutfitMagic;
    return kSkinOutfitHero;
}

void local_skin_suppress(bool suppress) {
    s_suppress = suppress;
}

bool coop_local_models_unsafe() {
    daAlink_c* alink = daAlink_getAlinkActorClass();
    return alink != nullptr && alink->mClothesChangeWaitTimer != 0;
}

// Makes the game build Link's models again, so a new choice (or a part that just finished
// loading) shows up without a scene change.
void local_skin_rebuild_link() {
    daAlink_c* alink = daAlink_getAlinkActorClass();
    if (alink == nullptr) return;
    if (alink->mClothesChangeWaitTimer != 0) return;
    if (alink->checkWolf()) {
        coop_log::info("model_manager: [SKIN] model change deferred until human");
        return;
    }
    alink->setClothesChange(0);
}

void mm_local_update() {
    static uint32_t s_tick = 0;
    ++s_tick;

    daAlink_c* me = daAlink_getAlinkActorClass();
    if (me != nullptr && me->mClothesChangeWaitTimer == 0 && me->mShieldChangeWaitTimer == 0 &&
        !dComIfGp_isEnableNextStage()) {
        J3DModel* const models[] = {me->mpLinkModel, me->mpLinkFaceModel, me->mpLinkHatModel,
            me->mpLinkHandModel, me->mpSwAModel, me->mpSwASheathModel, me->mpSwMModel,
            me->mpSwMSheathModel, me->mShieldModel};
        J3DModelData* worn[9] = {};
        int n = 0;
        for (J3DModel* m : models) {
            if (m != nullptr) worn[n++] = m->getModelData();
        }
        models_note_worn(worn, n);
    }

    repair_skin_tpose();
    if (me != nullptr) skins_warn_update(local_skin_outfit());
    skins_cycle_update();
    skins_outfit_cycle_update();

    if (s_tick % 60 == 0) {
        static char s_lastStage[9] = {};
        const char* stage = dComIfGp_getStartStageName();
        bool changed = false;
        if (stage != nullptr && std::strncmp(stage, s_lastStage, 8) != 0) {
            std::strncpy(s_lastStage, stage, 8);
            s_lastStage[8] = '\0';
            changed = true;
        }
        if (me != nullptr) skins_retry_tick(changed);
    }
    if (s_tick % 1200 == 0) coop_log::info("model_manager: [MEM] {}", coop_mem_status());
}

void mm_local_init() {
    mods::hook::add_post<LocalAramBmdHook>([](ModContext*, void* args, void* retval, void*) {
        J3DModelData** result = static_cast<J3DModelData**>(retval);
        if (result == nullptr || *result == nullptr || s_suppress) return;
        const u16 index = mods::arg<u16>(args, 1);
        remember_aram_original(index, *result);
        J3DModelData* mine = skins_local_aram_data(index);
        const char* file = skins_aram_file_for_index(index);
        if (mine == nullptr || !skin_fits_original(mine, *result, file)) return;
        models_reset_for_game(mine, file);
        *result = mine;
    });

    const ModResult aramResult = mods::hook::add_pre<LocalAramBmdHook>(
        [](ModContext*, void* args, void* retval, void*) -> HookAction {
            J3DModelData** result = static_cast<J3DModelData**>(retval);
            if (result == nullptr || s_suppress) return HOOK_CONTINUE;
            const u16 index = mods::arg<u16>(args, 1);
            u16 joints = 0;
            u16 mats = 0;
            if (!aram_original(index, joints, mats)) return HOOK_CONTINUE;
            J3DModelData* mine = skins_local_aram_data(index);
            const char* file = skins_aram_file_for_index(index);
            if (mine == nullptr || !skin_fits_counts(mine, joints, mats, file)) return HOOK_CONTINUE;
            models_reset_for_game(mine, file);
            *result = mine;
            return HOOK_SKIP_ORIGINAL;
        });
    coop_log::info("model_manager: [SKIN] held-item hook {}",
        aramResult == MOD_OK ? "attached" : "FAILED - held items will stay the game's own");

    mods::hook::add_post<LocalSkinResByNameHook>([](ModContext*, void* args, void* retval, void*) {
        void** result = static_cast<void**>(retval);
        if (result == nullptr || *result == nullptr) return;
        const char* resName = mods::arg<const char*>(args, 1);
        J3DModelData* mine = local_skin_for(mods::arg<const char*>(args, 0), resName);
        if (mine != nullptr && skin_fits_original(mine, static_cast<J3DModelData*>(*result), resName)) {
            models_reset_for_game(mine, resName);
            *result = mine;
        }
    });

    mods::hook::add_post<LocalSkinResByIndexHook>([](ModContext*, void* args, void* retval, void*) {
        void** result = static_cast<void**>(retval);
        if (result == nullptr || *result == nullptr || s_suppress) return;
        const char* arc = mods::arg<const char*>(args, 0);
        if (arc == nullptr || std::strcmp(arc, "Wmdl") != 0) return;
        if (mods::arg<int>(args, 1) != dRes_INDEX_WMDL_BMD_WL_e) return;
        J3DModelData* mine = skins_local_part_data(kSkinOutfitWolf, kSkinPartBody);
        if (mine != nullptr && skin_fits_original(mine, static_cast<J3DModelData*>(*result), "wl.bmd")) {
            models_reset_for_game(mine, "wl.bmd");
            *result = mine;
        }
    });

    const ModResult dtorResult = mods::hook::add_pre<MmAlinkDtorHook>(
        [](ModContext*, void*, void*, void*) -> HookAction {
            models_link_rebuilding();
            return HOOK_CONTINUE;
        });
    coop_log::info("model_manager: [SKIN] player hooks installed (alink destructor hook={})",
        static_cast<int>(dtorResult));
}
