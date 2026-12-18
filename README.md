# Model Manager

A Dusklight mod to swap, mix and recolor Link's models (Hero, Ordon, Zora, Magic Armor, wolf,
equipment), local only (no multiplayer). Windows and Android.

Based on the "customize" feature of [Crests of Courage](https://github.com/remiafterdark/crests-of-courage)
1.10.1 (MIT). See `CREDITS.md` and `LICENSE`.

## Status: 0.2.0 (first extraction, not yet tested in game)

Works in principle (static port, never run):
- model folders in `mod_data/dev.dysis.model_manager/models/` (same layout as Crests of Courage)
- presets (one model for every outfit) and mix-and-match per outfit, from the "Models" menu tab
- game hooks that give Link the chosen body/face/head/hands, the wolf, held items and equipment
- reliability fixes: out-of-memory failures are retried instead of cached forever, parts of other
  outfits are given back when memory is short, every failure is logged with its reason

Not done yet: live sword/shield swap without a reload, per-part mixing, recolor, Twilit Essentials
integration, preload at game start.

## Log

`mod_data/dev.dysis.model_manager/model-manager.log` (previous run: `.prev`). Look for `[SKIN]` and
`[models]` lines. `[models] ... used N KB while loading` lines are real memory measurements.

Model packs may contain data derived from Nintendo's game: use them personally, do not redistribute.
