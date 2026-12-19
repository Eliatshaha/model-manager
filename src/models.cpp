#include "util.hpp"
#include "models.hpp"
#include "print.hpp"
#include "d/d_com_inf_game.h"
#include "d/actor/d_a_alink.h"
#include "m_Do/m_Do_ext.h"
#include "JSystem/JKernel/JKRSolidHeap.h"
#include "m_Do/m_Do_mtx.h"
#include "d/d_kankyo.h"
#include "JSystem/JKernel/JKRExpHeap.h"
#include "JSystem/J3DGraphBase/J3DPacket.h"

#include "JSystem/J3DGraphAnimator/J3DMaterialAnm.h"
#include "JSystem/J3DGraphLoader/J3DModelLoader.h"

#include "d/d_resorce.h"
#include "d/d_drawlist.h"
#include "SSystem/SComponent/c_counter.h"
#include "mods/svc/hook.hpp"

#include <algorithm>
#include <cstdio>
#include <utility>
#include <string>
#include <fstream>
#include <cstring>
#include <unordered_set>
#include <unordered_map>
#include <vector>

bool g_mmLastLoadNoRoom = false;
bool models_last_load_no_room() {
    return g_mmLastLoadNoRoom;
}

#include "JSystem/J3DGraphLoader/J3DAnmLoader.h"

std::unordered_set<J3DModelData*> s_looseData;

struct FreshState {
    std::vector<J3DMaterialAnm*> anms;
    std::vector<J3DJointCallBack> callbacks;
    std::vector<J3DMtxCalc*> calcs;
    std::vector<bool> hidden;
};
std::unordered_map<J3DModelData*, FreshState> s_fresh;

int s_resetLogs = 0;

std::unordered_set<J3DModelData*> s_worn;

void remember_own_anms(J3DModelData* data) {
    if (data == nullptr) return;
    FreshState& f = s_fresh[data];
    f.anms.assign(data->getMaterialNum(), nullptr);
    for (u16 i = 0; i < data->getMaterialNum(); ++i) {
        J3DMaterial* material = data->getMaterialNodePointer(i);
        if (material != nullptr) f.anms[i] = material->getMaterialAnm();
    }
    f.callbacks.assign(data->getJointNum(), nullptr);
    f.calcs.assign(data->getJointNum(), nullptr);
    for (u16 i = 0; i < data->getJointNum(); ++i) {
        J3DJoint* joint = data->getJointNodePointer(i);
        if (joint == nullptr) continue;
        f.callbacks[i] = joint->getCallBack();
        f.calcs[i] = joint->getMtxCalc();
    }
    f.hidden.assign(data->getShapeNum(), false);
    for (u16 i = 0; i < data->getShapeNum(); ++i) {
        J3DShape* shape = data->getShapeNodePointer(i);
        if (shape != nullptr) f.hidden[i] = shape->checkFlag(J3DShpFlag_Visible);
    }
}

DEFINE_HOOK(&dRes_info_c::onWarpMaterial, WarpOnHook);
DEFINE_HOOK(&dRes_info_c::offWarpMaterial, WarpOffHook);

DEFINE_HOOK_SYMBOL("dRes_info_c::setWarpSRT", void(J3DModelData*, cXyz&, f32, f32), WarpSrtHook);

HookAction skip_if_loose(ModContext*, void* args, void*, void*) {
    return s_looseData.count(mods::arg<J3DModelData*>(args, 0)) != 0 ? HOOK_SKIP_ORIGINAL
                                                                     : HOOK_CONTINUE;
}

HookAction skip_switch_if_loose(ModContext* ctx, void* args, void* a, void* b) {
    return skip_if_loose(ctx, args, a, b);
}

void models_warp_guard_init() {
    const bool on = mods::hook::add_pre<WarpOnHook>(skip_switch_if_loose) == MOD_OK;
    const bool off = mods::hook::add_pre<WarpOffHook>(skip_switch_if_loose) == MOD_OK;
    const bool srt = mods::hook::add_pre<WarpSrtHook>(skip_if_loose) == MOD_OK;
    mm_log::info("model_manager: [models] warp guard {}", on && off && srt ? "attached" : "FAILED - "
        "warping in a custom model can crash");
}

size_t skins_free_unused_parts(size_t want);
u32 part_margin() {
    return skins_heap_margin_bytes();
}
std::unordered_map<J3DModelData*, JKRHeap*> s_partHeaps;

const char* s_lastPool = "?";

// Memory a part needs while it loads. Measured on real loads: 1.1x to 1.3x the file size for big files,
// up to 1.7x for small ones (fixed overhead), so 2x + 1 MB is a safe ceiling. The heap shrinks to the
// real size once the model is loaded.
u32 part_budget(std::streamoff size) {
    return static_cast<u32>(size) * 2u + 1024u * 1024u;
}

JKRHeap* part_heap_for(JKRHeap*, std::streamoff size, const char* path) {
    const u32 want = part_budget(size);
    const u32 margin = part_margin();
    for (int attempt = 0; attempt < 2; ++attempt) {
        // Candidate pools: the system heap (usually mostly empty) and the root heap; the one with the
        // biggest free block goes first.
        JKRHeap* pools[2] = {nullptr, nullptr};
        const char* names[2] = {"", ""};
        int n = 0;
        JKRHeap* sys = skins_use_system_heap() ? JKRHeap::getSystemHeap() : nullptr;
        JKRHeap* root = JKRHeap::getRootHeap();
        if (sys != nullptr) {
            pools[n] = sys;
            names[n++] = "system heap";
        }
        if (root != nullptr && root != sys) {
            pools[n] = root;
            names[n++] = "root heap";
        }
        if (n == 2 && pools[1]->getFreeSize() > pools[0]->getFreeSize()) {
            std::swap(pools[0], pools[1]);
            std::swap(names[0], names[1]);
        }
        for (int i = 0; i < n; ++i) {
            if (static_cast<u64>(pools[i]->getFreeSize()) < static_cast<u64>(want) + margin) continue;
            JKRHeap* heap = JKRSolidHeap::create(want, pools[i], false);
            if (heap != nullptr) {
                s_lastPool = names[i];
                return heap;
            }
        }
        if (attempt == 0) {
            const size_t freed = skins_free_unused_parts(static_cast<size_t>(want) + margin);
            mm_log::info("model_manager: [models] making room for '{}': {} KB given back", path, freed / 1024);
        }
    }
    // Not enough memory right now. This is transient: the caller retries later.
    g_mmLastLoadNoRoom = true;
    JKRHeap* sys = JKRHeap::getSystemHeap();
    JKRHeap* root = JKRHeap::getRootHeap();
    mm_log::warn("model_manager: [models] no room for '{}': needs {} KB (file {} KB x2 + 1 MB + {} KB margin); "
                 "largest free block: system heap {} KB, root heap {} KB",
        path, (static_cast<u64>(want) + margin) / 1024, static_cast<long long>(size) / 1024, margin / 1024,
        sys != nullptr ? sys->getFreeSize() / 1024 : 0, root != nullptr ? root->getFreeSize() / 1024 : 0);
    return nullptr;
}

// Logs how much memory a load really used, so the 3x budget can be tuned with real numbers.
void note_load_usage(JKRHeap* heap, std::streamoff size, const char* path) {
    if (heap == nullptr) return;
    const long reserved = static_cast<long>(part_budget(size));
    const long used = reserved - static_cast<long>(heap->getFreeSize());
    mm_log::info("model_manager: [models] '{}' used {} KB in the {} while loading (file {} KB, {:.2f}x)", path,
        used / 1024, s_lastPool, static_cast<long long>(size) / 1024,
        size > 0 ? static_cast<double>(used) / static_cast<double>(size) : 0.0);
}

J3DModelData* loadBmdDataFromFile(const char* path) {
    g_mmLastLoadNoRoom = false;
    if (path == nullptr) return nullptr;

    std::ifstream file(path_ci(std::filesystem::u8path(path)), std::ios::binary | std::ios::ate);
    if (!file) {
        mm_log::warn("model_manager: [models] cannot open '{}'", path);
        return nullptr;
    }
    const std::streamoff size = file.tellg();
    if (size <= 64 || size > 64 * 1024 * 1024) {
        mm_log::warn("model_manager: [models] '{}' is not a sensible size ({} bytes)", path,
            static_cast<long long>(size));
        return nullptr;
    }
    file.seekg(0);

    JKRHeap* root = JKRHeap::getRootHeap();
    if (root == nullptr) root = JKRHeap::getSystemHeap();
    JKRHeap* heap = root != nullptr ? part_heap_for(root, size, path) : nullptr;
    if (heap == nullptr) return nullptr;

    struct PartHeapGuard {
        JKRHeap* heap;
        bool keep = false;
        ~PartHeapGuard() {
            if (!keep && heap != nullptr) heap->destroy();
        }
    } guard{heap};
    void* buffer = heap->alloc(static_cast<u32>(size), 32);
    if (buffer == nullptr) {
        g_mmLastLoadNoRoom = true;
        mm_log::warn("model_manager: [models] no room for '{}' ({} bytes)", path,
            static_cast<long long>(size));
        return nullptr;
    }
    if (!file.read(static_cast<char*>(buffer), size)) {
        mm_log::warn("model_manager: [models] short read on '{}'", path);
        return nullptr;
    }

    if (std::memcmp(buffer, "J3D2", 4) != 0) {
        mm_log::warn("model_manager: [models] '{}' is not a J3D model file", path);
        return nullptr;
    }

    const u32 kBmwrLoadFlags = 0x59040030;

    struct CurrentHeapFor {
        explicit CurrentHeapFor(JKRHeap* heap) : mPrevious(heap->becomeCurrentHeap()) {}
        ~CurrentHeapFor() {
            if (mPrevious != nullptr) mPrevious->becomeCurrentHeap();
        }
        JKRHeap* mPrevious;
    } heapScope(heap);
    J3DModelData* data = J3DModelLoaderDataBase::load(buffer, kBmwrLoadFlags);
    if (data == nullptr || data->getMaterialNum() == 0 || data->getShapeTable() == nullptr ||
        data->getShapeTable()->getShapeNum() == 0 || data->getMaterialNodePointer(0) == nullptr) {
        mm_log::warn("model_manager: [models] '{}' has no usable materials or shapes", path);
        return nullptr;
    }

    for (u16 i = 0; i < data->getMaterialNum(); ++i) {
        J3DMaterial* material = data->getMaterialNodePointer(i);
        if (material == nullptr) continue;
        material->change();
        J3DMaterialAnm* anm = new J3DMaterialAnm();
        if (anm == nullptr) return nullptr;
        material->setMaterialAnm(anm);
    }
    if (data->newSharedDisplayList(J3DMdlFlag_UseSingleDL) != kJ3DError_Success) {
        g_mmLastLoadNoRoom = true;
        mm_log::warn("model_manager: [models] '{}': no room for its display list", path);
        return nullptr;
    }
    data->simpleCalcMaterial(const_cast<MtxP>(j3dDefaultMtx));
    data->makeSharedDL();

    mm_log::info("model_manager: [models] loaded '{}' ({} joints, {} materials)", path,
        data->getJointNum(), data->getMaterialNum());
    s_looseData.insert(data);
    remember_own_anms(data);
    guard.keep = true;
    note_load_usage(heap, size, path);
    static_cast<JKRSolidHeap*>(heap)->adjustSize();
    s_partHeaps[data] = heap;
    return data;
}

void models_reset_for_game(J3DModelData* data, const char* what) {
    const auto it = s_fresh.find(data);
    if (it == s_fresh.end()) return;
    const FreshState& f = it->second;
    if (s_worn.count(data) != 0) return;

    int patterns = 0, foreign = 0, joints = 0, shapes = 0;
    for (u16 i = 0; i < data->getMaterialNum() && i < f.anms.size(); ++i) {
        J3DMaterial* material = data->getMaterialNodePointer(i);
        if (material == nullptr || f.anms[i] == nullptr) continue;
        if (material->getMaterialAnm() != f.anms[i]) ++foreign;
        for (int t = 0; t < 8; ++t) {
            if (f.anms[i]->getTexNoAnm(t).getAnimation() != nullptr) {
                ++patterns;
                break;
            }
        }
        f.anms[i]->initialize();
        material->setMaterialAnm(f.anms[i]);
    }
    for (u16 i = 0; i < data->getJointNum() && i < f.calcs.size(); ++i) {
        J3DJoint* joint = data->getJointNodePointer(i);
        if (joint == nullptr) continue;
        if (joint->getMtxCalc() != f.calcs[i] || joint->getCallBack() != f.callbacks[i]) ++joints;
        joint->setMtxCalc(f.calcs[i]);
        joint->setCallBack(f.callbacks[i]);
    }
    for (u16 i = 0; i < data->getShapeNum() && i < f.hidden.size(); ++i) {
        J3DShape* shape = data->getShapeNodePointer(i);
        if (shape == nullptr) continue;
        if (shape->checkFlag(J3DShpFlag_Visible) != f.hidden[i]) ++shapes;
        if (f.hidden[i]) shape->hide(); else shape->show();
    }
    if (patterns + foreign + joints + shapes > 0) {

        if (s_resetLogs++ < 12) {
            mm_log::info("model_manager: [SKIN-ANM] '{}' reset: patterns={} anmSlots={} jointHooks={} shapes={}", what != nullptr ? what : "?", patterns, foreign, joints,
                shapes);
        }
    }
}

void models_note_worn(J3DModelData* const* worn, int count) {
    s_worn.clear();
    for (int i = 0; i < count; ++i) {
        if (worn[i] != nullptr) s_worn.insert(worn[i]);
    }
}

void models_link_rebuilding() {
    s_worn.clear();
    s_resetLogs = 0;
}

bool models_part_in_use(J3DModelData* data) {
    if (data == nullptr) return false;
    return s_worn.count(data) != 0;
}

bool models_link_settled() {
    return !s_worn.empty();
}

size_t models_free_part(J3DModelData* data) {
    const auto it = s_partHeaps.find(data);
    if (it == s_partHeaps.end() || models_part_in_use(data)) return 0;
    JKRHeap* heap = it->second;
    const size_t bytes = heap->getHeapSize();
    s_partHeaps.erase(it);
    s_looseData.erase(data);
    s_fresh.erase(data);
    heap->destroy();
    return bytes;
}

bool models_is_skin(J3DModelData* data) {
    return data != nullptr && s_fresh.count(data) != 0;
}

u32 game_bmd_type(const char* path) {
    struct Tag {
        const char* file;
        u32 type;
    };
    static const Tag kTags[] = {
        {"al_swm.bmd", 'BMWE'}, {"al_podm.bmd", 'BMWE'},
        {"al_bottle.bmd", 'BMDE'}, {"al_ib.bmd", 'BMDE'}, {"al_kantera.bmd", 'BMDE'},
        {"al_bow.bmd", 'BMDR'}, {"al_crod.bmd", 'BMDR'}, {"al_hs.bmd", 'BMDR'},
        {"al_hs_kusari.bmd", 'BMDR'}, {"al_hs_tip.bmd", 'BMDR'}, {"al_pachi.bmd", 'BMDR'},
        {"al_pend.bmd", 'BMDR'}, {"al_wf.bmd", 'BMDR'}, {"o_gd_hk.bmd", 'BMDR'},
        {"o_gd_nv.bmd", 'BMDR'}, {"o_gd_worm.bmd", 'BMDR'}, {"footmark.bmd", 'BMDR'},
        {"al_boom.bmd", 'BMDR'}, {"al_sp.bmd", 'BMDR'}, {"al_arrow.bmd", 'BMDR'},
        {"al_bomb.bmd", 'BMDR'}, {"ef_ktglow.bmd", 'BMDR'},
    };
    const char* base = path;
    for (const char* c = path; *c != '\0'; ++c) {
        if (*c == '/' || *c == '\\') base = c + 1;
    }
    for (const Tag& t : kTags) {
#if defined(_WIN32)
        if (_stricmp(base, t.file) == 0) return t.type;
#else
        if (strcasecmp(base, t.file) == 0) return t.type;
#endif
    }
    return 'BMWR';
}

bool type_has_warp(u32 type) {
    return type == 'BMWR' || type == 'BMWE';
}

J3DModelData* load_bmd_with_warp(const char* path, const char* who) {
    g_mmLastLoadNoRoom = false;
    if (path == nullptr) return nullptr;
    std::ifstream file(path_ci(std::filesystem::u8path(path)), std::ios::binary | std::ios::ate);
    if (!file) return nullptr;
    const std::streamoff size = file.tellg();
    if (size <= 64 || size > 64 * 1024 * 1024) return nullptr;
    file.seekg(0);
    JKRHeap* root = JKRHeap::getRootHeap();
    if (root == nullptr) root = JKRHeap::getSystemHeap();
    JKRHeap* heap = root != nullptr ? part_heap_for(root, size, path) : nullptr;
    if (heap == nullptr) return nullptr;
    void* buffer = heap->alloc(static_cast<u32>(size), 32);
    if (buffer == nullptr) g_mmLastLoadNoRoom = true;
    if (buffer == nullptr || !file.read(static_cast<char*>(buffer), size) || std::memcmp(buffer, "J3D2", 4) != 0) {
        heap->destroy();
        return nullptr;
    }
    const u32 type = game_bmd_type(path);
    JKRHeap* previous = heap->becomeCurrentHeap();
    J3DModelData* data = dRes_info_c::loaderBasicBmd(type, buffer);
    if (previous != nullptr) previous->becomeCurrentHeap();
    if (data == nullptr || data->getMaterialNum() == 0 || data->getMaterialNodePointer(0) == nullptr) {
        mm_log::warn("model_manager: [models] '{}' warp load failed, using plain copy",
            path);
        heap->destroy();
        return nullptr;
    }
    note_load_usage(heap, size, path);
    static_cast<JKRSolidHeap*>(heap)->adjustSize();
    s_partHeaps[data] = heap;
    if (type_has_warp(type)) {
        mm_log::info("model_manager: [models] loaded '{}' for {} (warp material)", path, who);
    } else {

        s_looseData.insert(data);
        mm_log::info("model_manager: [models] loaded '{}' for {} (no warp)", path, who);
    }
    remember_own_anms(data);
    return data;
}

J3DModelData* loadBmdDataForLink(const char* path) {
    return load_bmd_with_warp(path, "you");
}

// ---- models for held equipment (sword, sheath, shield) ------------------------------------------

namespace {
struct ModelHeap {
    J3DModel* model = nullptr;
    JKRSolidHeap* heap = nullptr;
};
const int kModelHeapMax = 64;
ModelHeap s_modelHeaps[kModelHeapMax];

// The pool (system heap or root heap) with the most room, if it has at least `need` bytes.
JKRHeap* pool_with_room(u32 need) {
    JKRHeap* sys = skins_use_system_heap() ? JKRHeap::getSystemHeap() : nullptr;
    JKRHeap* root = JKRHeap::getRootHeap();
    JKRHeap* best = sys;
    if (best == nullptr || (root != nullptr && root->getFreeSize() > best->getFreeSize())) best = root;
    if (best == nullptr || static_cast<u64>(best->getFreeSize()) < need) return nullptr;
    return best;
}
}  // namespace

J3DModel* mm_create_model(J3DModelData* data) {
    if (data == nullptr) return nullptr;
    const u32 flags = 0x11000284u | J3DDiffFlag_KonstColor | J3DDiffFlag_TexGen;

    int slot = -1;
    for (int i = 0; i < kModelHeapMax; ++i) {
        if (s_modelHeaps[i].model == nullptr) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        mm_log::warn("model_manager: [models] too many held-item models alive");
        return nullptr;
    }

    const u32 kSizes[] = {512u * 1024u, 2u * 1024u * 1024u};
    JKRSolidHeap* heap = nullptr;
    J3DModel* model = nullptr;
    for (u32 size : kSizes) {
        JKRHeap* parent = pool_with_room(size);
        if (parent == nullptr) continue;
        heap = JKRSolidHeap::create(size, parent, false);
        if (heap == nullptr) continue;
        JKRHeap* previous = heap->becomeCurrentHeap();
        model = mDoExt_J3DModel__create(data, 0x80000, flags);
        if (previous != nullptr) previous->becomeCurrentHeap();
        if (model != nullptr) break;
        heap->destroy();
        heap = nullptr;
    }
    if (model == nullptr) {
        mm_log::warn("model_manager: [models] no room for a held-item model");
        return nullptr;
    }
    heap->adjustSize();
    s_modelHeaps[slot].model = model;
    s_modelHeaps[slot].heap = heap;
    return model;
}

void mm_free_model(J3DModel* model) {
    if (model == nullptr) return;
    for (ModelHeap& m : s_modelHeaps) {
        if (m.model != model) continue;
        m.heap->destroy();
        m = ModelHeap{};
        return;
    }
    JKR_DELETE(model);
}

std::string mm_mem_status() {

    const auto kb = [](JKRHeap* h, char* out, size_t n) {
        if (h == nullptr) {
            std::snprintf(out, n, "-");
            return;
        }
        std::snprintf(out, n, "%ld/%ldK", static_cast<long>(h->getTotalFreeSize() / 1024),
            static_cast<long>(h->getFreeSize() / 1024));
    };
    char cur[32], sys[32], zel[32], game[32], arc[32], root[32];
    JKRHeap* current = JKRHeap::getCurrentHeap();
    kb(current, cur, sizeof(cur));
    kb(JKRHeap::getSystemHeap(), sys, sizeof(sys));
    kb(mDoExt_getZeldaHeap(), zel, sizeof(zel));
    kb(mDoExt_getGameHeap(), game, sizeof(game));
    kb(mDoExt_getArchiveHeap(), arc, sizeof(arc));
    kb(JKRHeap::getRootHeap(), root, sizeof(root));
    char buf[320];
    std::snprintf(buf, sizeof(buf),
        "current=%s:%s system=%s zelda=%s game=%s archive=%s root=%s",
        current != nullptr && current->getName() != nullptr ? current->getName() : "?", cur, sys,
        zel, game, arc, root);
    return buf;
}
