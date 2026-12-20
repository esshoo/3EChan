#pragma once

namespace ThreeChanLevelEditorUI {

// "Level Editor" tab of the 3EChan window: level picker and the button that
// opens the visual editor.
void DrawTab();

// Visual editor (viewport overlay, gizmo, outliner, properties, add palette).
// Called by the DebugUI every frame while it is visible.
void DrawEditor();

}
