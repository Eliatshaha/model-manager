# Extraction map (from Crests of Courage 1.10.1, src/)

How Link's model is replaced (4 hooks, all in puppet.cpp):
1. dRes_control_c::getRes(arc, name) post-hook -> local_skin_for() -> table kLinkFiles
   (Kmdl/al.bmd = Hero body, Mmdl/ml.bmd = Magic body, ...). Replaces only if joints AND materials
   equal the vanilla part (skin_fits_counts).
2. dRes_control_c::getRes(arc, index) post-hook: wolf only (Wmdl / dRes_INDEX_WMDL_BMD_WL_e).
3. daAlink_c::loadAramBmd pre+post: held items.
4. daAlink_c destructor pre-hook: models_link_rebuilding().

Take: skins.cpp (scanner/config/slots/cache), models.cpp (loader, heaps), local part of puppet.cpp
(hooks, kLinkFiles, skin_fits_*, guard_skin_data), Models tab of menu.cpp.
Replace: coop_toast, colors_invalidate_self, coop_debug_force_transform, ganon_skin_*.
Decouple: private_* heaps (puppet-only), coop_create_model.
Drop: everything else (online, world, enemies, boss, voices, rando...).
Still to read: features.cpp (SWAPDIAG rebuild on outfit change), mod.cpp:1527 coop_local_models_unsafe.

Known bugs to fix in the new core:
- part_data(): failed load cached forever (skins.cpp). forget_failures() ignores s_loadedCutscenes.
- part_heap_for(): needs largest free block >= 3*size + 1 MB + 4 MB margin, only 2 attempts,
  "no room" log capped at 8 lines (models.cpp).
Fix plan: transient vs permanent failures with retry/backoff, preload on selection, measured heap
budget (adjustSize() already shrinks after load, so 3x is a peak), one failure cache, no log cap.

Features requested: easy switching, recolor, mix 'n match (per PART, not only per outfit),
later folders for sumo Link / Yeti Tunic / Ordon hero tunic (Twilit Essentials).


## State at 0.2.0
Ported: skins.cpp, models.cpp (trimmed), mm_local.cpp (hooks, outfit detection, T-pose repair,
per-frame upkeep), mm_compat.cpp (toast, own log file, stubs), util.*, mm.hpp, UI in mod.cpp.
Reliability changes (all marked in code): models.cpp part_heap_for (margin from config var
heap_margin_mb, detailed "no room" log, g_mmLastLoadNoRoom flag), skins.cpp part_data / cutscene /
equipment loaders (transient vs permanent, backoff 1/2/5/10 s, retry on scene change, rebuild Link
when a waiting part loads), skins_free_unused_parts (only the worn outfit's parts are protected),
forget_failures clears equipment/cutscene failures.
Known gap: ensure_system_heap_capacity() (from CoC) may carve a 32 MB system heap out of the root heap
on first load; check the log line "system heap expanded" when analysing memory.


## State at 0.3.0
Removed from the CoC code: puppets/multiplayer models, builtin skins (Ganondorf etc.), voices, shipped
models unpacking, overlays, hash sync, debug cycles, draw guard, object-archive loaders. Renamed coop_ -> mm_.
Added: colors.cpp (trimmed CoC colors, per-model recolor by texture name), per-part choices
(config vars part_<outfit>_<part>), Equipment/Colors/outfit detail panes, memory pool selection
(system heap + root heap), config vars heap_margin_mb (default 0) and use_system_heap (default true).
