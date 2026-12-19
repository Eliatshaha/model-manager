# Model Manager

A Dusklight mod to swap, mix and recolor Link's models (Hero, Ordon, Zora, Magic Armor, wolf,
equipment), local only (no multiplayer). Windows and Android.

Based on the "customize" feature of [Crests of Courage](https://github.com/remiafterdark/crests-of-courage)
1.10.1 (MIT). See `CREDITS.md` and `LICENSE`.

## Status: 0.3.1 (static port, partly tested in game)

- model folders in `mod_data/dev.dysis.model_manager/models/` (same layout as Crests of Courage)
- presets (one model for every outfit it covers) and **mix and match per piece**: body, face, head and
  hands of every outfit can come from different models
- **Equipment tab**: a model for all equipment, or one per sword, shield and item
- **Colors**: recolors the game's textures and the textures of custom models (by name)
- memory: models load into the system heap or the root heap (whichever has more room), with a budget
  measured from real loads (2x file size + 1 MB); out-of-memory failures are retried instead of cached
- every failure is logged with its reason

Equipment (swords, sheaths, shields) is swapped live on Link's existing models, as in Crests of Courage.

Not done yet: Twilit Essentials integration, held items other than swords/shield live (bow, hookshot... are applied when the game loads them).

## Log

`mod_data/dev.dysis.model_manager/model-manager.log` (previous run: `.prev`). Look for `[SKIN]`,
`[models]` and `[COLORS]` lines.

Model packs may contain data derived from Nintendo's game: use them personally, do not redistribute.
