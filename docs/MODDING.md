# ReChan drag-and-drop mods

Place each mod in its own folder under `~mods`. No manifest is required.
The mod folder name is the mod name. Mods load alphabetically unless
`~mods/mods.ini` specifies a load order; later mods win conflicts.

When the game is built with `MOD_LOADER`, open **Options > Mods** to browse
every mod folder and enable or disable it. The list scrolls with menu controls
or the mouse wheel. Changes are saved to the `[blacklist]` section of
`~mods/mods.ini` and the override index reloads immediately; reload the current
level (or restart the game) to replace assets that were already in memory.

Asset identity comes from its filename. Recognized `levels/<level>` and
`characters/<character>` folders provide an optional scope. A scoped asset is
preferred over a global asset with the same name.

```text
~mods/MyMod/
  textures/name.png
  sounds/name.wav
  sounds/rs0000/sample00.wav
  sounds/dialog/c01_d010_v00.wav
  geometry/name.glb
  levels/lev01/
    geometry/barrel.glb
    textures/wall.png
    parameters_petal00.json
  characters/jackie/
    jackie.glb
    textures/face.png
```

- PNG replaces a texture with the same asset name.
- WAV replaces a sound with the same asset name.
- GLB replaces a model or geometry resource with the same asset name.
- JSON is reserved for typed game and level parameters.

Invalid overrides are ignored and the original game asset remains active.

Fresh DebugUI dumps embed baseline metadata directly inside each GLB and PNG.
An untouched dumped file keeps the native engine asset active, preserving
engine-only behavior, materials, palettes, and lighting exactly. Editing and
saving the file changes/removes that baseline match and activates the override.
This metadata is contained in the asset itself; there is no sidecar or manifest.

Dialogue audio is exported from `RSDIALOG.DLG` as
`sounds/dialog/cCC_dDDD_vVV.wav`: character index, dialog ID, and randomized
variant index. Keep that filename to replace exactly that spoken variant.

## Level parameters

The DebugUI exporter writes one `parameters_petalNN.json` file for each WDB
database in a level. These files use the schema
`rechan.level-parameters.v1`. Objects are matched by `kind`, `name`, and their
stable `ordinal`, then
validated fields such as positions, bounds, paths, mesh filenames, and typed
attributes are applied before blocks and gameplay objects are constructed.
Generated files include a `sourceFingerprint`. The loader refuses to apply a
file to a different level or petal database, and unchanged values are true
no-ops.

For a hand-written mod, `parameters.json` is also accepted as a fallback for
every petal. Unknown objects, fields, or attributes are ignored. A malformed
file leaves the original database unchanged.

Visual GLB geometry overrides do not replace the game's collision geometry.
Collision-related paths, volumes, bounds, and other database objects should be
edited through the typed parameter JSON when available.

## 3EChan Level Editor

Press **Ctrl+M** for the DebugUI, open **Windows > 3EChan > Level Editor**,
load a level and press **Open visual editor**. Gameplay freezes and the view
becomes an editor camera:

| Input | Action |
|---|---|
| Right mouse + move | look around |
| W A S D / Q E, Shift | fly, faster |
| Mouse wheel | camera speed |
| Left click | select an object (colored icon) |
| Drag the red / green / blue arrows | move along X / Y / Z |
| Drag the yellow square | move on the ground plane |
| Delete, Ctrl+D, Ctrl+Z | delete, duplicate, undo |
| F | focus the selected object |
| Ctrl+S, F5 | save, apply (save + reload the level) |

Windows: **Objects** (every object of the level grouped by category, with
search), **Properties** (position, rotation, type, attributes, zone bounds,
revert), **Add object** (adds a copy of any enemy, generator, pickup, door or
interactive object of the level in front of the camera).

Changes are written to `~mods/<mod name>/levels/levXX/parameters_petalNN.json`
with the fingerprint of the original level: changed objects in the exporter
format, deleted objects as `"deleted": true` (kept in place with an unused
type so other objects keep their ordinals), and new objects as
`"added": true` with full data and `attributeOrder`. **Apply** saves and
reloads the level so the game rebuilds its objects. The game files are never
modified; saving with no changes removes the file for that level part.
Geometry blocks and zone paths can be moved and edited but not deleted or added.
