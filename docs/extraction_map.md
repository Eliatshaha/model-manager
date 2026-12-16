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
