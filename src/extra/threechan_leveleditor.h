#pragma once

#include "core.h"
#include "extra/parameterdata.h"

#include <string>
#include <vector>

class Database;
class Thing;
class Camera;

// 3EChan visual level editor.
//
// The editor works on the live WDB database of the loaded level petal:
// moving, editing, deleting (type/subtype 0xFFFF) and adding (appended
// objects with unique names) all happen in memory, and Save writes the
// difference from the original game data as a drag-and-drop mod at
// ~mods/<mod>/levels/levXX/parameters_petalNN.json. Apply = save + reload the
// petal so the game rebuilds its objects. Original game files are never touched.
namespace ThreeChanLevelEditor {

// ---- capture of the original level data -----------------------------------

// Called by World right after a petal's WDB is scanned and before any mod
// parameter override is applied, so the captured state is the original data.
void OnPetalScanned(Database* database, s32 levelID, u32 petalIndex);

bool HasCapture();
s32 CapturedLevelID();
u32 CapturedPetalIndex();

// Live objects of the current petal (pointers are valid for this frame only).
std::vector<WDBParameterObject> CollectLiveObjects();
bool FindLiveObject(const std::string& kind, const std::string& name, u32 ordinal, WDBParameterObject& out);

// ---- object state ----------------------------------------------------------

bool IsAdded(const WDBParameterObject& object);
bool IsDeleted(const WDBParameterObject& object);
bool IsChanged(const WDBParameterObject& object); // modified, added or deleted
u32 CountChanged();

bool CanDelete(const WDBParameterObject& object);
bool CanDuplicate(const WDBParameterObject& object);

// Category used for colors and the palette.
enum class Category { Player, Enemy, Boss, Generator, Pickup, Door, Interactive, Zone, Point, Mesh, Other };
Category GetCategory(const WDBParameterObject& object);
const char* GetCategoryName(Category category);
std::string DescribeObject(const WDBParameterObject& object); // e.g. "Thug 2", "Enemy generator"

// ---- editing (every call records an undo step) ------------------------------

// Records the current values of an object before a continuous edit (drag,
// property field). Call once when the edit starts.
void BeginEdit(const WDBParameterObject& object);

// For property fields: Remember() stores the values while no field is active;
// CommitRemembered() pushes them as one undo step on the first change.
void Remember(const WDBParameterObject& object);
void CommitRemembered();

// Moves an object; volumes move their bounds with them, and the matching
// runtime thing (if any) follows so the change is visible right away.
void MoveObject(const WDBParameterObject& object, const LVector& newPos);

void DeleteObject(const WDBParameterObject& object);

// Creates a copy (unique name) at newPos. Returns false when not possible.
bool DuplicateObject(const WDBParameterObject& object, const LVector& newPos, WDBParameterObject& outCreated);

// Restores the original values (an added object is removed, a deleted one restored).
bool RevertObject(const WDBParameterObject& object);

bool Undo();
bool CanUndo();
bool CanRedo();
bool Redo();

// Replaces a string attribute value (the database owns attribute strings).
void SetAttributeString(DBRoot* root, u32 attribIndex, const char* value);

// Runtime thing built from this object, if it exists.
Thing* FindLiveThing(const WDBParameterObject& object);

// ---- saving ----------------------------------------------------------------

bool IsValidModName(const std::string& modName);
std::string BuildModFilePath(const std::string& modName);

// Writes every changed object to the mod file and reloads the mod index.
// When nothing is changed the file for this petal is removed.
bool SaveMod(const std::string& modName, std::string& outPath, u32& outCount, std::string& error);

// Queues a reload of the captured level petal so saved changes take effect.
bool ReloadCurrentPetal();

// ---- editor mode -------------------------------------------------------------

struct EditorCamera {
    bool valid = false;
    f32 x = 0.0f, y = 0.0f, z = 0.0f; // eye in world units
    f32 yaw = 0.0f;                   // radians, around the vertical axis
    f32 pitch = 0.0f;                 // radians, + looks "up"
    f32 speed = 1200.0f;              // world units per second
    f32 upSign = -1.0f;               // world Y direction that is "up" on screen
};

void SetEditorOpen(bool open);
bool IsEditorOpen();

// True while the editor is open over a level in Play (gameplay keeps running).
bool IsEditorModeActive();

// Editor camera vs. play camera. While the editor camera is active the player
// does not receive game input and the view is the editor fly camera.
void SetPlayMode(bool play);
bool IsPlayMode();
bool IsEditorCameraActive();

EditorCamera& GetEditorCamera();
void GetCameraForward(f32& fx, f32& fy, f32& fz);
void FocusCameraOn(const LVector& point);
// Looks down at a whole box (a scene) from above and in front.
void FocusCameraOnBox(const LVector& lo, const LVector& hi);
LVector GetPlacementPoint(); // point in front of the camera for new objects

// Called by the game loop each frame, after gameplay and before rendering.
void UpdateEditorFrame();

// World box around what the player sees for an object: the live model when the
// object has one (moving with gameplay), else a small box or the zone bounds.
// Returns true when the box comes from a live model.
bool GetObjectBounds(const WDBParameterObject& object, LVector& outMin, LVector& outMax);

// The 8 corners of the box around an object (rotated with the model when it
// has one). Corner index bits: 1 = +x side, 2 = top, 4 = +z side.
// outAnchor is where the model stands (live position) or the object position.
bool GetObjectCorners(const WDBParameterObject& object, LVector outCorners[8], LVector& outAnchor);

// Applies the editor camera pose to the game camera (called from the camera's
// think while the editor camera is active, so the game camera does not fight it).
void ApplyEditorPose(Camera& camera);

// ---- whole-game templates --------------------------------------------------

struct GlobalTemplate {
    std::string character;   // character name (LENNY, CLOWN, ...)
    std::string variant;     // DB subtype name (attribute 0x0C)
    std::string label;       // character / variant
    u16 thingType = 0;
    u32 levelFile = 0;       // RTARGET/LEVxx.LCF it comes from
    bool likelyBoss = false; // appears once in its level part
    const char* kind = "point";
    const DBRoot* root = nullptr;
};

// Every character (humanoid) object found in all level files, one per
// character + variant. Loaded on first use.
const std::vector<GlobalTemplate>& GetGlobalTemplates();

// Adds a copy of a template (from any level) to the current level at pos.
// Characters are attached to the active zone around pos so they wake up.
bool AddFromTemplate(const GlobalTemplate& tmpl, const LVector& pos, WDBParameterObject& outCreated);

// Adds a copy of an object of the current level at pos (same zone fix-up).
bool AddCopyOf(const WDBParameterObject& object, const LVector& pos, WDBParameterObject& outCreated);

// Builds a sample custom level on the current level part: a ring of different
// characters from the whole game and extra pickups around Jackie's start
// point, saved as the mod "3EChanArena" and applied.
bool BuildSampleLevel(std::string& message);

// ---- editing folder and export ----------------------------------------------
// Saves go to ~editor/<project>/levels/...; the game only shows them while an
// editing session is open. ExportProject copies the project into ~mods so it
// shows in normal play.
void SetEditingSession(bool active);
bool IsEditingSession();
void SetProject(const std::string& name);
const std::string& GetProject();
// Called after a level part is scanned: applies the project's saved file
// instead of mods while editing. Returns true when it did.
bool ApplyStagingOverride(Database* database, s32 levelID, u32 petalIndex);
std::vector<std::string> ListProjects();
bool ExportProject(const std::string& name, std::string& message);
// Starts editing a mod: copies ~mods/<name> into the editing folder (if the
// project does not exist yet) and makes it the current project.
bool OpenModInProject(const std::string& name, std::string& message);

// Rebuilds the runtime thing of an object from its current data, so changes
// to type, rotation or attributes show immediately.
void RespawnLive(const WDBParameterObject& object);

// True when the editor's copy of the level does not match the level that is
// running (for example right after entering a level); reload to fix it.
bool CaptureIsStale();

// Jackie's position in level coordinates (where his model is drawn).
LVector GetJackiePosition();

// New empty level: removes every enemy, boss, generator and pickup of the
// loaded level part (the map, Jackie, doors and zones stay) and saves it as
// its own mod, ready to be filled from the add bar.
bool BuildEmptyLevel(const std::string& modName, std::string& message);

// ---- view mode -----------------------------------------------------------------
// While the editor camera is active and freeze is on, the level is only shown:
// nobody moves, fights or spawns (AI::MoveThings only removes deleted things).
void SetFreeze(bool freeze);
bool IsFreezeEnabled();
bool IsSimulationFrozen();

// ---- scenario --------------------------------------------------------------------
// How objects of the level are tied together, read from attributes that name
// other objects (the same attributes the game reads).
enum class LinkKind {
    Zone,           // character -> the fight zone it stays in (its boundaries)
    DoorUnlock,     // door -> zone: the door opens when every enemy of the zone is beaten
    DoorTarget,     // door -> where it leads
    TriggerTarget,  // trigger -> what it switches
    GeneratorZone,  // enemy generator -> zone it fills
    GeneratorSpawn, // enemy generator -> point enemies come from
    Teleport,       // teleporter / exit -> destination point
    SubZone,        // part of a zone -> the zone
    Other,          // any other attribute naming an object
};
struct ScenarioLink {
    int from = -1;    // object holding the attribute (index into the list given)
    int to = -1;      // object it names
    LinkKind kind = LinkKind::Other;
    u32 attribId = 0;
    bool implicit = false; // character in a zone by position, without an attribute
};
std::vector<ScenarioLink> BuildScenarioLinks(const std::vector<WDBParameterObject>& objects);
bool IsCharacter(const WDBParameterObject& object);
// True when the object is in the level with a model the game draws.
bool HasVisibleModel(const WDBParameterObject& object);
// Centre of an object: the zone box centre for zones, the live model for things.
LVector GetObjectCentre(const WDBParameterObject& object);
// Enemy type an enemy generator makes (0 when none).
u32 GetGeneratedType(const WDBParameterObject& object);

// ---- rotate / resize -------------------------------------------------------------
// Facing (yaw) in game units (65536 = full turn). The running model turns too.
s32 GetYaw(const WDBParameterObject& object);
void SetYaw(const WDBParameterObject& object, s32 yaw);
// Zones / blocks (box size) and spheres (radius) can change size; models keep
// the size the game gives them.
bool CanResize(const WDBParameterObject& object);
// Half sizes of the box (or radius in x for spheres), around the centre.
bool GetHalfSize(const WDBParameterObject& object, LVector& outHalf);
void SetHalfSize(const WDBParameterObject& object, const LVector& half);

// ---- level map -------------------------------------------------------------------
// A level has up to 3 parts (petals); the game loads one part at a time. A part
// is a chain of blocks (attribute 15 = block number, 17 = next/previous override,
// as Block::GetNextBlockNumber reads it). Jackie leaves an area through a
// Teleporter (often behind a door that opens when its zone is cleared), which
// drops him on another block. A scene is the run of blocks from the start of
// the part, or from a block a Teleporter lands on, to the next such block.
struct SceneExit {
    int teleporter = -1; // object index
    int door = -1;       // door that leads to the teleporter (-1: none)
    int zone = -1;       // zone that must be cleared to open the door (-1: none)
    int trigger = -1;    // trigger that switches the teleporter (-1: none)
    int target = -1;     // destination point
    int toScene = -1;
    u32 fromBlock = 0;
    u32 toBlock = 0;
};
struct LevelScene {
    std::vector<u32> blocks;    // in chain order
    LVector min = {}, max = {}; // bounds of its blocks
    std::vector<int> objects;   // object indices inside its blocks
    std::vector<SceneExit> exits;
    std::vector<int> entries;   // scenes that lead here
    int enemies = 0;
    int zones = 0;
};
std::vector<LevelScene> BuildScenes(const std::vector<WDBParameterObject>& objects,
                                    const std::vector<ScenarioLink>& links);
// Block an object stands in (attribute 15 when the game gives one, else by
// position); -1 when it is outside every block.
int BlockOfObject(const WDBParameterObject& object);
bool GetBlockBounds(u32 blockNum, LVector& outMin, LVector& outMax);
// Bounds of what the block draws (its geometry), else its volume.
bool GetBlockDrawnBounds(u32 blockNum, LVector& outMin, LVector& outMax);
// Draw only these blocks while the editor camera is on (empty: the whole level).
void SetShownBlocks(const std::vector<u32>& blocks);
bool IsBlockShown(u32 blockNum);
bool HasShownBlocks();

// Restores the loaded level part to the original game: drops unsaved edits,
// deletes this part's file from the mod, reloads.
// wholeMod: removes every level part of the mod, not only this one.
bool RestoreOriginal(const std::string& modName, bool wholeMod, std::string& message);

}
