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

Press **Ctrl+M** for the DebugUI, open **Windows > Level Editor** (under 3EChan),
load a level and press **Open visual editor**. The level keeps running; the
view switches to an editor camera and the player gets no input until you press
**Tab** (play as Jackie) — Tab again returns to the editor camera.

| Input | Action |
|---|---|
| Hold right mouse + move | look around |
| Hold right mouse + W A S D / Q E | fly (Shift faster, wheel = speed) |
| Mouse wheel / middle mouse drag | move forward / pan |
| Left click on a model | select it (a box shows the selected model) |
| Drag the red / green / blue arrows | move along X / Y / Z |
| Drag the yellow square | move on the ground plane |
| Arrows, Page Up / Down | nudge the selection (grid step) |
| R / Shift+R | rotate 90 degrees |
| Delete, Ctrl+D, Ctrl+Z | delete, duplicate, undo |
| F, Esc | focus, deselect |
| Tab | editor camera / play as Jackie |
| Ctrl+S, F5 | save, apply (save + reload the level) |
| F1 | shortcut list |

Windows: **Objects** (outliner with search), **Properties**, and the **Add
bar**: *Game characters* lists every character variant found in all level
files (RTARGET/LEV*.LCF), *This level's objects* lists the copyable objects of
the current level. New characters are attached to the active zone around them.
The character manager has 8 slots (PSX: 4) so characters the level did not
load can be added; characters from other levels may show wrong textures.

**Create sample level** (Level Editor tab) keeps the current map and adds a
ring of different characters from the whole game plus extra items around
Jackie's start point, saved as the mod `3EChanArena`.

**Editing folder and export.** Saves go to the editing folder
`~editor/<project>/levels/levXX/parameters_petalNN.json`. While the editor is
open the game uses the project's files instead of mods for that level part;
when it closes the level reloads and only exported mods apply. **Export to
mods** copies the project's levels into `~mods/<project>` (replacing that
mod's levels) so it shows in normal play. Adding, deleting, undoing and
property edits update the running level immediately (the object's runtime
thing is spawned, removed or rebuilt).

Exported files use the same format as `~mods/<mod name>/levels/levXX/parameters_petalNN.json`
with the fingerprint of the original level: changed objects in the exporter
format, deleted objects as `"deleted": true` (kept in place with an unused
type so other objects keep their ordinals), and new objects as
`"added": true` with full data and `attributeOrder`. **Apply** saves and
reloads the level so the game rebuilds its objects. The game files are never
modified; saving with no changes removes the file for that level part.
New map geometry and collision cannot be edited yet.
