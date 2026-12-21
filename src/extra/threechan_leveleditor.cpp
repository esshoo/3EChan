#include "extra/threechan_leveleditor.h"
#include "extra/parameterdata.h"

#include "ai/humanoid.h"
#include "ai/obstacle.h"
#include "ai/player.h"
#include "gen/charmgr.h"
#include "gen/model.h"
#include "p3d/fileio.h"
#include "p3d/hash.h"
#include "ai/thing.h"
#include "gen/ai.h"
#include "gen/camera.h"
#include "gen/database.h"
#include "gen/display.h"
#include "gen/game.h"
#include "gen/world.h"
#include "gen/block.h"
#include "gen/blockmgr.h"
#include "gen/geometry.h"
#include "extra/modloader.h"
#include "pc/apppaths.h"
#include "pc/debugui.h"
#include "pc/log.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <fstream>
#include <unordered_map>
#include <utility>

namespace {

constexpr u16 kDeletedMarker = 0xFFFF;

struct ObjectValues {
    u16 type = 0;
    u16 subType = 0;
    LVector pos = {};
    s32 field40 = 0;
    s32 field44 = 0;
    s32 field48 = 0;
    s32 radius = 0;
    LVector boundsMin = {};
    LVector boundsMax = {};
};

struct OriginalAttribute {
    u16 id = 0;
    u16 type = 0;
    u32 value = 0;
    std::string text;
};

struct OriginalObject {
    std::string serialized;
    ObjectValues values;
    std::vector<OriginalAttribute> attributes;
};

struct Capture {
    bool valid = false;
    s32 levelID = -1;
    u32 petalIndex = 0;
    u32 fingerprint = 0;
    std::unordered_map<std::string, OriginalObject> objects;
};

struct UndoStep {
    std::string kind;
    std::string name;
    u32 ordinal = 0;
    bool created = false; // undo removes an object this step added
    ObjectValues before;
};

std::vector<UndoStep> g_redo;
Capture g_capture;
std::vector<UndoStep> g_undo;
UndoStep g_remembered;
bool g_rememberedValid = false;
bool g_editorOpen = false;
constexpr const char* kEditorDir = "~editor"; // in-game editing folder
bool g_playMode = false;
bool g_editingSession = false;
std::string g_project = "3EChanLevels";
ThreeChanLevelEditor::EditorCamera g_camera;

bool IsKind(const WDBParameterObject& object, const char* kind) {
    return object.kind && std::strcmp(object.kind, kind) == 0;
}

bool IsVolumeLike(const WDBParameterObject& object) {
    return IsKind(object, "volume") || IsKind(object, "block");
}

std::string Identity(const char* kind, const char* name, u32 ordinal) {
    std::string key = kind ? kind : "";
    key += '\n';
    key += name ? name : "";
    key += '\n';
    key += std::to_string(ordinal);
    return key;
}

std::string Identity(const WDBParameterObject& object) {
    return Identity(object.kind, object.root ? object.root->GetName() : "", object.ordinal);
}

ObjectValues ReadValues(const WDBParameterObject& object) {
    ObjectValues values;
    const DBRoot* root = object.root;
    values.type = root->type;
    values.subType = root->subType;
    values.pos = root->pos;
    values.field40 = root->field40;
    values.field44 = root->field44;
    values.field48 = root->field48;
    if (IsKind(object, "sphere")) {
        values.radius = static_cast<const DBSphere*>(root)->radius;
    }
    else if (IsVolumeLike(object)) {
        const DBVolume* volume = static_cast<const DBVolume*>(root);
        values.boundsMin = volume->bboxMin;
        values.boundsMax = volume->bboxMax;
    }
    return values;
}

void WriteValues(const WDBParameterObject& object, const ObjectValues& values) {
    DBRoot* root = object.root;
    root->type = values.type;
    root->subType = values.subType;
    root->pos = values.pos;
    root->field40 = values.field40;
    root->field44 = values.field44;
    root->field48 = values.field48;
    if (IsKind(object, "sphere")) {
        static_cast<DBSphere*>(root)->radius = values.radius;
    }
    else if (IsVolumeLike(object)) {
        DBVolume* volume = static_cast<DBVolume*>(root);
        volume->bboxMin = values.boundsMin;
        volume->bboxMax = values.boundsMax;
    }
}

OriginalObject CaptureObject(const WDBParameterObject& object) {
    OriginalObject original;
    original.serialized = SerializeWDBParameterObject(object);
    original.values = ReadValues(object);
    const DBRoot* root = object.root;
    for (u32 i = 0; i < root->attribCount; ++i) {
        const DBAttrib& attrib = root->attribs[i];
        OriginalAttribute copy;
        copy.id = attrib.id;
        copy.type = attrib.type;
        copy.value = attrib.value;
        if (attrib.type == 0 && attrib.strValue) copy.text = attrib.strValue;
        original.attributes.push_back(std::move(copy));
    }
    return original;
}

const OriginalObject* FindOriginal(const WDBParameterObject& object) {
    const auto it = g_capture.objects.find(Identity(object));
    return it == g_capture.objects.end() ? nullptr : &it->second;
}

bool CaptureMatchesWorld() {
    if (!g_capture.valid || !g_game) return false;
    World* world = g_game->GetWorld();
    if (!world) return false;
    return world->GetCurLevelID() == g_capture.levelID
        && world->GetCurrentPetalIndex() == g_capture.petalIndex;
}

void PushUndo(const WDBParameterObject& object, bool created) {
    UndoStep step;
    step.kind = object.kind;
    step.name = object.root->GetName();
    step.ordinal = object.ordinal;
    step.created = created;
    step.before = ReadValues(object);
    g_undo.push_back(std::move(step));
    if (g_undo.size() > 256) g_undo.erase(g_undo.begin());
    g_redo.clear();
}

void SyncLiveThing(const WDBParameterObject& object, const LVector& oldPos) {
    Thing* thing = ThreeChanLevelEditor::FindLiveThing(object);
    if (!thing) return;
    thing->pos.x += object.root->pos.x - oldPos.x;
    thing->pos.y += object.root->pos.y - oldPos.y;
    thing->pos.z += object.root->pos.z - oldPos.z;
    thing->UpdatePosition();
}

Thing* FindThingIn(ccList& list, u32 nameCRC, const LVector& near, s64& bestDistance) {
    Thing* best = nullptr;
    for (ccMinNode* node = list.head; node; node = node->next) {
        Thing* thing = static_cast<Thing*>(static_cast<ccNode*>(node));
        if (!thing || thing->GetNameCRC() != nameCRC || (thing->flags & TF_DEAD)) continue;
        const s64 dx = static_cast<s64>(thing->pos.x) - near.x;
        const s64 dy = static_cast<s64>(thing->pos.y) - near.y;
        const s64 dz = static_cast<s64>(thing->pos.z) - near.z;
        const s64 distance = dx * dx + dy * dy + dz * dz;
        if (distance < bestDistance) {
            bestDistance = distance;
            best = thing;
        }
    }
    return best;
}

std::string AddedRecord(const WDBParameterObject& object) {
    std::string text = SerializeWDBParameterObject(object);
    if (text.empty() || text.back() != '}') return text;
    text.pop_back();
    text += ",\"added\":true,\"attributeOrder\":[";
    for (u32 i = 0; i < object.root->attribCount; ++i) {
        if (i) text += ',';
        text += std::to_string(object.root->attribs[i].id);
    }
    text += "]}";
    return text;
}

std::string DeletedRecord(const WDBParameterObject& object) {
    std::string text = "{\"kind\":\"";
    text += object.kind;
    text += "\",\"name\":\"";
    for (const char* c = object.root->GetName(); c && *c; ++c) {
        if (*c == '"' || *c == '\\') text += '\\';
        text += *c;
    }
    text += "\",\"ordinal\":" + std::to_string(object.ordinal) + ",\"deleted\":true}";
    return text;
}

} // namespace

namespace ThreeChanLevelEditor {

Thing* FindLiveThing(const WDBParameterObject& object);
void SetProject(const std::string& name);

namespace {
// Spawns the runtime thing of a level object now (same call as AI::Populate),
// so a new object shows up immediately instead of after a reload.
Thing* SpawnLive(const WDBParameterObject& object) {
    DBRoot* root = object.root;
    if (!g_ai || !root || root->type != 6 || FindLiveThing(object)) return nullptr;
    if (IsKind(object, "point")) {
        if (root->subType == 0) return nullptr; // player start
        const DBAttrib* a5 = root->FindAttrib(5);
        return g_ai->AddThingNoTagList(root->GetName(), root->subType, &root->pos, reinterpret_cast<const SVector*>(&root->field40),
                                       a5 ? a5->strValue : nullptr, root);
    }
    if (IsKind(object, "mesh")) {
        const DBMesh* mesh = static_cast<const DBMesh*>(root);
        return g_ai->AddThingNoTagList(root->GetName(), root->subType, &root->pos, reinterpret_cast<const SVector*>(&root->field40),
                                       mesh->fileName, root);
    }
    // Lines and volumes (zones, doors, triggers) are wired up at level load;
    // they become active after Apply.
    return nullptr;
}

// Removes the runtime thing the way the game removes dead things.
void KillLive(Thing* thing) {
    if (thing && thing != Player::s_player) thing->Kill();
}

// After an edit changed whether an object exists, make the level match.
void SyncExistence(const WDBParameterObject& object, Thing* before) {
    if (object.root->type == kDeletedMarker) KillLive(before);
    else if (!before) SpawnLive(object);
}
} // namespace

bool CloneRoot(const char* kind, const DBRoot* source, const LVector& newPos, WDBParameterObject& outCreated);

// ---- capture ------------------------------------------------------------------

void OnPetalScanned(Database* database, s32 levelID, u32 petalIndex) {
    // A different level part has its own coordinates: start the editor camera
    // again from the game view there.
    if (g_capture.levelID != levelID || g_capture.petalIndex != petalIndex) g_camera.valid = false;
    g_capture = {};
    g_undo.clear();
    g_rememberedValid = false;
    if (!database) return;

    g_capture.levelID = levelID;
    g_capture.petalIndex = petalIndex;
    g_capture.fingerprint = ComputeWDBParameterFingerprint(database);
    for (const WDBParameterObject& object : CollectWDBParameterObjects(database)) {
        g_capture.objects.emplace(Identity(object), CaptureObject(object));
    }
    g_capture.valid = true;
}

bool HasCapture() {
    return CaptureMatchesWorld();
}

s32 CapturedLevelID() {
    return g_capture.levelID;
}

u32 CapturedPetalIndex() {
    return g_capture.petalIndex;
}

std::vector<WDBParameterObject> CollectLiveObjects() {
    if (!CaptureMatchesWorld()) return {};
    return CollectWDBParameterObjects(g_database);
}

bool FindLiveObject(const std::string& kind, const std::string& name, u32 ordinal, WDBParameterObject& out) {
    for (const WDBParameterObject& object : CollectLiveObjects()) {
        if (object.ordinal == ordinal && kind == object.kind && name == object.root->GetName()) {
            out = object;
            return true;
        }
    }
    return false;
}

// ---- state ----------------------------------------------------------------------

bool IsAdded(const WDBParameterObject& object) {
    return object.root && !FindOriginal(object);
}

bool IsDeleted(const WDBParameterObject& object) {
    return object.root && object.root->type == kDeletedMarker && object.root->subType == kDeletedMarker;
}

bool IsChanged(const WDBParameterObject& object) {
    const OriginalObject* original = FindOriginal(object);
    if (!original) return !IsDeleted(object); // added (an added+deleted object is gone)
    return original->serialized != SerializeWDBParameterObject(object);
}

u32 CountChanged() {
    u32 count = 0;
    for (const WDBParameterObject& object : CollectLiveObjects()) {
        if (IsChanged(object)) ++count;
    }
    return count;
}

bool CanDelete(const WDBParameterObject& object) {
    return IsKind(object, "point") || IsKind(object, "sphere") || IsKind(object, "volume")
        || IsKind(object, "mesh") || IsKind(object, "line");
}

bool CanDuplicate(const WDBParameterObject& object) {
    return CanDelete(object) && !IsDeleted(object);
}

Category GetCategory(const WDBParameterObject& object) {
    const DBRoot* root = object.root;
    if (!root) return Category::Other;
    if (root->type == 6) {
        const u16 sub = root->subType;
        if (sub == AITypes::TT_PLAYER) return Category::Player;
        if (sub == AITypes::TT_GRONTAR || sub == AITypes::TT_PAUL || sub == AITypes::TT_OSCAR
            || sub == AITypes::TT_DANTE || sub == AITypes::TT_BUTCH || sub == AITypes::TT_BOSS) {
            return Category::Boss;
        }
        if (sub >= AITypes::TT_HUMANOID_FIRST && sub <= AITypes::TT_HUMANOID_LAST) return Category::Enemy;
        if (sub == AITypes::TT_GENERATOR || sub == AITypes::TT_ENEMYGENERATOR || sub == AITypes::TT_THROWGENERATOR) {
            return Category::Generator;
        }
        if (sub == AITypes::TT_COLLECTIBLE || sub == AITypes::TT_COLLECTIBLE_OBJ
            || (sub >= AITypes::TT_OBSTACLE_FIRST && sub <= AITypes::TT_OBSTACLE_LAST)) {
            return Category::Pickup;
        }
        if (sub == AITypes::TT_DOOR || sub == AITypes::TT_TELEPORTER || sub == AITypes::TT_TRAPDOOR) {
            return Category::Door;
        }
        return Category::Interactive;
    }
    if (IsVolumeLike(object)) return Category::Zone;
    if (IsKind(object, "point") || IsKind(object, "sphere") || IsKind(object, "path")) return Category::Point;
    if (IsKind(object, "mesh")) return Category::Mesh;
    return Category::Other;
}

const char* GetCategoryName(Category category) {
    switch (category) {
        case Category::Player: return "Player";
        case Category::Enemy: return "Enemies";
        case Category::Boss: return "Bosses";
        case Category::Generator: return "Generators";
        case Category::Pickup: return "Pickups";
        case Category::Door: return "Doors";
        case Category::Interactive: return "Interactive";
        case Category::Zone: return "Zones";
        case Category::Point: return "Points";
        case Category::Mesh: return "Meshes";
        default: return "Other";
    }
}

std::string DescribeObject(const WDBParameterObject& object) {
    const DBRoot* root = object.root;
    if (!root) return {};
    char text[64];
    if (root->type == 6) {
        const u16 sub = root->subType;
        switch (sub) {
            case AITypes::TT_PLAYER: return "Jackie start";
            case AITypes::TT_GRONTAR: return "Grontar";
            case AITypes::TT_PAUL: return "Paul";
            case AITypes::TT_OSCAR: return "Oscar";
            case AITypes::TT_DANTE: return "Dante";
            case AITypes::TT_BUTCH: return "Butch";
            case AITypes::TT_OSCAR_HENCHMAN: return "Oscar henchman";
            case AITypes::TT_GENERATOR: return "Generator";
            case AITypes::TT_ENEMYGENERATOR: return "Enemy generator";
            case AITypes::TT_THROWGENERATOR: return "Throw generator";
            case AITypes::TT_DOOR: return "Door";
            case AITypes::TT_TELEPORTER: return "Teleporter";
            case AITypes::TT_TRAPDOOR: return "Trapdoor";
            case AITypes::TT_PLATFORM: return "Platform";
            case AITypes::TT_LAUNCHER: return "Launcher";
            case AITypes::TT_CONVEYOR: return "Conveyor";
            case AITypes::TT_EXPLOSIVE:
            case AITypes::TT_EXPLOSIVE_OBJ: return "Explosive";
            case AITypes::TT_DESTRUCTIBLE:
            case AITypes::TT_DESTRUCTIBLE_DP: return "Destructible";
            case AITypes::TT_CRUSHER: return "Crusher";
            case AITypes::TT_PUSHABLE: return "Pushable";
            case AITypes::TT_PENDULUM: return "Pendulum";
            case AITypes::TT_TABLE: return "Table";
            case AITypes::TT_TRIGGERTHING: return "Trigger";
            case AITypes::TT_COLLECTIBLE:
            case AITypes::TT_COLLECTIBLE_OBJ: return "Collectible";
            case AITypes::TT_BOSS: return "Boss";
            default: break;
        }
        if (sub >= AITypes::TT_THUG1 && sub <= AITypes::TT_THUG8) {
            std::snprintf(text, sizeof(text), "Thug %u", static_cast<unsigned>(sub));
            return text;
        }
        if (sub >= AITypes::TT_HUMANOID_FIRST && sub <= AITypes::TT_HUMANOID_LAST) {
            std::snprintf(text, sizeof(text), "Enemy %u", static_cast<unsigned>(sub));
            return text;
        }
        if (sub >= AITypes::TT_OBSTACLE_FIRST && sub <= AITypes::TT_OBSTACLE_LAST) {
            std::snprintf(text, sizeof(text), "Object %u", static_cast<unsigned>(sub));
            return text;
        }
        std::snprintf(text, sizeof(text), "Thing %u", static_cast<unsigned>(sub));
        return text;
    }
    if (IsKind(object, "volume") && root->subType == 300) return "Fight zone";
    if (IsKind(object, "point") && root->type == 110) return "Cutscene point";
    std::snprintf(text, sizeof(text), "%s %u/%u", object.kind, static_cast<unsigned>(root->type),
                  static_cast<unsigned>(root->subType));
    return text;
}

// ---- editing -----------------------------------------------------------------------

void BeginEdit(const WDBParameterObject& object) {
    if (object.root) PushUndo(object, false);
}

void Remember(const WDBParameterObject& object) {
    if (!object.root) return;
    g_remembered.kind = object.kind;
    g_remembered.name = object.root->GetName();
    g_remembered.ordinal = object.ordinal;
    g_remembered.created = false;
    g_remembered.before = ReadValues(object);
    g_rememberedValid = true;
}

void CommitRemembered() {
    if (!g_rememberedValid) return;
    g_undo.push_back(g_remembered);
    if (g_undo.size() > 256) g_undo.erase(g_undo.begin());
    g_rememberedValid = false;
}

void MoveObject(const WDBParameterObject& object, const LVector& newPos) {
    if (!object.root) return;
    DBRoot* root = object.root;
    const LVector oldPos = root->pos;
    if (oldPos.x == newPos.x && oldPos.y == newPos.y && oldPos.z == newPos.z) return;
    root->pos = newPos;
    if (IsVolumeLike(object)) {
        DBVolume* volume = static_cast<DBVolume*>(root);
        const s32 dx = newPos.x - oldPos.x;
        const s32 dy = newPos.y - oldPos.y;
        const s32 dz = newPos.z - oldPos.z;
        volume->bboxMin.x += dx; volume->bboxMin.y += dy; volume->bboxMin.z += dz;
        volume->bboxMax.x += dx; volume->bboxMax.y += dy; volume->bboxMax.z += dz;
    }
    SyncLiveThing(object, oldPos);
}

void DeleteObject(const WDBParameterObject& object) {
    if (!CanDelete(object) || IsDeleted(object)) return;
    PushUndo(object, false);
    KillLive(FindLiveThing(object));
    object.root->type = kDeletedMarker;
    object.root->subType = kDeletedMarker;
}

bool DuplicateObject(const WDBParameterObject& object, const LVector& newPos, WDBParameterObject& outCreated) {
    if (!CanDuplicate(object)) return false;
    return CloneRoot(object.kind, object.root, newPos, outCreated);
}

bool CloneRoot(const char* kind, const DBRoot* source, const LVector& newPos, WDBParameterObject& outCreated) {
    if (!g_database || !source || !kind) return false;
    const WDBParameterObject object{ kind, const_cast<DBRoot*>(source), 0 };

    // Unique name: <source>_eN.
    std::string base = source->GetName() ? source->GetName() : "obj";
    if (const size_t cut = base.rfind("_e"); cut != std::string::npos && cut + 2 < base.size()
        && base.find_first_not_of("0123456789", cut + 2) == std::string::npos) {
        base.resize(cut);
    }
    const std::vector<WDBParameterObject> live = CollectLiveObjects();
    std::string name;
    for (u32 n = 1; n < 10000; ++n) {
        name = base + "_e" + std::to_string(n);
        bool taken = false;
        for (const WDBParameterObject& other : live) {
            if (std::strcmp(other.root->GetName(), name.c_str()) == 0) {
                taken = true;
                break;
            }
        }
        if (!taken) break;
    }

    DBRoot* copy = nullptr;
    if (IsKind(object, "point")) copy = new DBPoint();
    else if (IsKind(object, "sphere")) {
        DBSphere* sphere = new DBSphere();
        sphere->radius = static_cast<const DBSphere*>(source)->radius;
        copy = sphere;
    }
    else if (IsKind(object, "volume")) {
        DBVolume* volume = new DBVolume();
        const DBVolume* from = static_cast<const DBVolume*>(source);
        volume->bboxMin = from->bboxMin;
        volume->bboxMax = from->bboxMax;
        volume->scriptAxis = from->scriptAxis;
        copy = volume;
    }
    else if (IsKind(object, "mesh")) {
        DBMesh* mesh = new DBMesh();
        const DBMesh* from = static_cast<const DBMesh*>(source);
        if (from->fileName) mesh->SetFileName(from->fileName, static_cast<u32>(std::strlen(from->fileName)));
        copy = mesh;
    }
    else {
        DBLine* line = new DBLine();
        for (const DBLineVertex* v = static_cast<const DBLineVertex*>(static_cast<const DBLine*>(source)->vertices.head);
             v; v = static_cast<const DBLineVertex*>(v->next)) {
            line->AddVertex(v->x, v->y, v->z);
            ++line->vertexCount;
        }
        copy = line;
    }

    copy->SetName(name.c_str(), 1);
    copy->type = source->type;
    copy->subType = source->subType;
    copy->pos = source->pos;
    copy->field40 = source->field40;
    copy->field44 = source->field44;
    copy->field48 = source->field48;
    if (source->attribCount) {
        copy->AllocatePermanentAttributeArray(source->attribCount);
        for (u32 i = 0; i < source->attribCount; ++i) {
            const DBAttrib& attrib = source->attribs[i];
            if (attrib.type == 0) copy->AddPermanentAttribString(i, attrib.id, attrib.strValue ? attrib.strValue : "");
            else copy->AddPermanentAttribNumber(i, attrib.id, attrib.value);
        }
    }

    if (!g_database->AppendEditorObject(kind, copy)) {
        delete copy;
        return false;
    }

    WDBParameterObject created;
    if (!FindLiveObject(kind, name, 0, created)) return false;
    // Place without moving a runtime thing (the copy has none until Apply).
    const LVector oldPos = created.root->pos;
    created.root->pos = newPos;
    if (IsKind(created, "volume")) {
        DBVolume* volume = static_cast<DBVolume*>(created.root);
        const s32 dx = newPos.x - oldPos.x, dy = newPos.y - oldPos.y, dz = newPos.z - oldPos.z;
        volume->bboxMin.x += dx; volume->bboxMin.y += dy; volume->bboxMin.z += dz;
        volume->bboxMax.x += dx; volume->bboxMax.y += dy; volume->bboxMax.z += dz;
    }
    PushUndo(created, true);
    SpawnLive(created);
    outCreated = created;
    return true;
}

void SetAttributeString(DBRoot* root, u32 attribIndex, const char* value) {
    if (!root || attribIndex >= root->attribCount) return;
    DBAttrib& attrib = root->attribs[attribIndex];
    const char* source = value ? value : "";
    if (attrib.type == 0 && attrib.strValue && std::strcmp(attrib.strValue, source) == 0) return;
    if (attrib.type == 0) delete[] attrib.strValue;
    const size_t length = std::strlen(source);
    char* copy = new char[length + 1];
    std::memcpy(copy, source, length + 1);
    attrib.type = 0;
    attrib.strValue = copy;
}

bool RevertObject(const WDBParameterObject& object) {
    if (!object.root) return false;
    const OriginalObject* original = FindOriginal(object);
    if (!original) {
        // An added object: removing it is the original state.
        PushUndo(object, false);
        KillLive(FindLiveThing(object));
        object.root->type = kDeletedMarker;
        object.root->subType = kDeletedMarker;
        return true;
    }

    PushUndo(object, false);
    Thing* live = FindLiveThing(object);
    const LVector oldPos = object.root->pos;
    WriteValues(object, original->values);
    DBRoot* root = object.root;
    for (u32 i = 0; i < root->attribCount && i < original->attributes.size(); ++i) {
        const OriginalAttribute& saved = original->attributes[i];
        DBAttrib& attrib = root->attribs[i];
        if (attrib.id != saved.id) continue;
        if (saved.type == 0) {
            SetAttributeString(root, i, saved.text.c_str());
        }
        else {
            if (attrib.type == 0) {
                delete[] attrib.strValue;
                attrib.strValue = nullptr;
            }
            attrib.type = saved.type;
            attrib.value = saved.value;
        }
    }
    SyncLiveThing(object, oldPos);
    SyncExistence(object, live);
    return true;
}

bool CanUndo() {
    return !g_undo.empty() && CaptureMatchesWorld();
}

bool Undo() {
    while (!g_undo.empty()) {
        UndoStep step = std::move(g_undo.back());
        g_undo.pop_back();
        WDBParameterObject object;
        if (!FindLiveObject(step.kind, step.name, step.ordinal, object)) continue;
        UndoStep redo = step;
        redo.before = ReadValues(object); // state to go back to on redo
        g_redo.push_back(std::move(redo));
        Thing* live = FindLiveThing(object);
        if (step.created) {
            KillLive(live);
            object.root->type = kDeletedMarker;
            object.root->subType = kDeletedMarker;
            return true;
        }
        const LVector oldPos = object.root->pos;
        WriteValues(object, step.before);
        SyncLiveThing(object, oldPos);
        SyncExistence(object, live);
        return true;
    }
    return false;
}

bool CanRedo() {
    return !g_redo.empty();
}

bool Redo() {
    while (!g_redo.empty()) {
        UndoStep step = std::move(g_redo.back());
        g_redo.pop_back();
        WDBParameterObject object;
        if (!FindLiveObject(step.kind, step.name, step.ordinal, object)) continue;
        UndoStep undo = step;
        undo.before = ReadValues(object);
        g_undo.push_back(std::move(undo));
        Thing* live = FindLiveThing(object);
        const LVector oldPos = object.root->pos;
        WriteValues(object, step.before);
        SyncLiveThing(object, oldPos);
        SyncExistence(object, live);
        return true;
    }
    return false;
}

Thing* FindLiveThing(const WDBParameterObject& object) {
    if (!g_ai || !object.root || object.root->type != 6) return nullptr;
    const u32 crc = object.root->GetNameCRC();
    s64 best = INT64_MAX;
    Thing* found = nullptr;
    if (Thing* t = FindThingIn(g_ai->humanoidList, crc, object.root->pos, best)) found = t;
    if (Thing* t = FindThingIn(g_ai->moveList, crc, object.root->pos, best)) found = t;
    if (Thing* t = FindThingIn(g_ai->pickupList, crc, object.root->pos, best)) found = t;
    if (Thing* t = FindThingIn(g_ai->inactivePickupList, crc, object.root->pos, best)) found = t;
    return found;
}

// ---- saving ----------------------------------------------------------------------

bool IsValidModName(const std::string& modName) {
    if (modName.empty() || modName.size() > 48) return false;
    for (const char c : modName) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
            || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

std::string BuildModFilePath(const std::string& modName) {
    // Saves go to the editing folder; only Export copies a project into ~mods.
    char relative[96];
    std::snprintf(relative, sizeof(relative), "levels/lev%02d/parameters_petal%02u.json",
                  g_capture.levelID, g_capture.petalIndex);
    return std::string(kEditorDir) + "/" + modName + "/" + relative;
}

bool SaveMod(const std::string& modName, std::string& outPath, u32& outCount, std::string& error) {
    outCount = 0;
    outPath.clear();
    if (!CaptureMatchesWorld()) {
        error = "No level is loaded for editing.";
        return false;
    }
    if (!IsValidModName(modName)) {
        error = "Mod name may only use letters, digits, '_' and '-'.";
        return false;
    }

    std::vector<std::string> records;
    for (const WDBParameterObject& object : CollectLiveObjects()) {
        if (!IsChanged(object)) continue;
        if (IsAdded(object)) records.push_back(AddedRecord(object));
        else if (IsDeleted(object)) records.push_back(DeletedRecord(object));
        else records.push_back(SerializeWDBParameterObject(object));
    }

    const std::filesystem::path path = BuildModFilePath(modName);
    outPath = path.generic_string();
    std::error_code ec;

    if (records.empty()) {
        std::filesystem::remove(path, ec);
#ifdef MOD_LOADER
        ModLoader::Instance().Reload();
#endif
        LOG("[3EChanLevelEditor] No changes; removed %s", outPath.c_str());
        return true;
    }

    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
        error = "Could not create the mod folder.";
        return false;
    }

    const std::filesystem::path temporary = path.string() + ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            error = "Could not open the mod file for writing.";
            return false;
        }
        char fingerprintText[16];
        std::snprintf(fingerprintText, sizeof(fingerprintText), "%08x", g_capture.fingerprint);
        out << "{\n  \"schema\": \"rechan.level-parameters.v1\",\n"
            << "  \"sourceFingerprint\": \"" << fingerprintText << "\",\n"
            << "  \"editor\": \"3EChan Level Editor\",\n"
            << "  \"objects\": [\n";
        for (size_t i = 0; i < records.size(); ++i) {
            out << "    " << records[i];
            if (i + 1 < records.size()) out << ',';
            out << '\n';
        }
        out << "  ]\n}\n";
        if (!out.good()) {
            error = "Failed while writing the mod file.";
            return false;
        }
    }
    std::filesystem::rename(temporary, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        std::filesystem::rename(temporary, path, ec);
        if (ec) {
            error = "Could not replace the mod file.";
            return false;
        }
    }

#ifdef MOD_LOADER
    ModLoader::Instance().Reload();
#endif
    outCount = static_cast<u32>(records.size());
    LOG("[3EChanLevelEditor] Saved %u changed object(s) to %s", outCount, outPath.c_str());
    return true;
}

bool ReloadCurrentPetal() {
    World* world = g_game ? g_game->GetWorld() : nullptr;
    if (!world) return false;
    const GameState state = g_game->GetState();
    if (state != GameState::PrePlay && state != GameState::Play) return false;

    world->SetTargetLevelPetal(world->GetCurrentLevelIndex(), world->GetCurrentPetalIndex());
    world->ResetLevel();
    g_game->SetState(GameState::QueueLevelPetalLoad);
    LOG("[3EChanLevelEditor] Queued reload of level %d petal %u", g_capture.levelID, g_capture.petalIndex);
    return true;
}

// ---- editor mode -------------------------------------------------------------------

void SetEditorOpen(bool open) {
    g_editorOpen = open;
    g_playMode = false;
    if (!open) g_camera.valid = false;
}

void SetPlayMode(bool play) {
    g_playMode = play;
}

bool IsPlayMode() {
    return g_playMode;
}

bool IsEditorCameraActive() {
    return !g_playMode && IsEditorModeActive();
}

bool IsEditorOpen() {
    return g_editorOpen;
}

bool IsEditorModeActive() {
    return g_editorOpen && DebugUI::IsEnabled() && g_game && g_game->GetState() == GameState::Play
        && CaptureMatchesWorld() && g_display && g_display->GetCamera();
}

EditorCamera& GetEditorCamera() {
    return g_camera;
}

void GetCameraForward(f32& fx, f32& fy, f32& fz) {
    const f32 cp = std::cos(g_camera.pitch);
    fx = cp * std::sin(g_camera.yaw);
    fy = g_camera.upSign * std::sin(g_camera.pitch);
    fz = cp * std::cos(g_camera.yaw);
}

void FocusCameraOn(const LVector& point) {
    f32 fx, fy, fz;
    GetCameraForward(fx, fy, fz);
    constexpr f32 distance = 4000.0f;
    g_camera.x = static_cast<f32>(point.x) - fx * distance;
    g_camera.y = static_cast<f32>(point.y) - fy * distance;
    g_camera.z = static_cast<f32>(point.z) - fz * distance;
}

void FocusCameraOnBox(const LVector& lo, const LVector& hi) {
    const f32 sx = static_cast<f32>(hi.x - lo.x), sy = static_cast<f32>(hi.y - lo.y), sz = static_cast<f32>(hi.z - lo.z);
    const f32 size = std::sqrt(sx * sx + sy * sy + sz * sz);
    g_camera.pitch = -0.75f; // looking down
    f32 fx, fy, fz;
    GetCameraForward(fx, fy, fz);
    const f32 distance = std::max(2000.0f, size * 0.8f);
    g_camera.x = (lo.x + hi.x) * 0.5f - fx * distance;
    g_camera.y = (lo.y + hi.y) * 0.5f - fy * distance;
    g_camera.z = (lo.z + hi.z) * 0.5f - fz * distance;
}

LVector GetPlacementPoint() {
    f32 fx, fy, fz;
    GetCameraForward(fx, fy, fz);
    constexpr f32 distance = 1200.0f;
    return { static_cast<s32>(g_camera.x + fx * distance), static_cast<s32>(g_camera.y + fy * distance),
             static_cast<s32>(g_camera.z + fz * distance) };
}

namespace {
void EnsureEditorCamera(Camera& cameraRef) {
    Camera* camera = &cameraRef;
    if (!g_camera.valid) {
        // Start from the current game view.
        const LVector& eye = camera->GetPosition();
        const LVector& target = camera->GetTargetPos();
        g_camera.x = static_cast<f32>(eye.x);
        g_camera.y = static_cast<f32>(eye.y);
        g_camera.z = static_cast<f32>(eye.z);
        if (Player::s_player) {
            g_camera.upSign = (eye.y < Player::s_player->pos.y) ? -1.0f : 1.0f;
        }
        const f32 dx = static_cast<f32>(target.x - eye.x);
        const f32 dy = static_cast<f32>(target.y - eye.y);
        const f32 dz = static_cast<f32>(target.z - eye.z);
        g_camera.yaw = std::atan2(dx, dz);
        g_camera.pitch = std::atan2(g_camera.upSign * dy, std::sqrt(dx * dx + dz * dz));
        g_camera.valid = true;
    }
}

void PoseFromEditorCamera(Camera& camera) {
    EnsureEditorCamera(camera);
    f32 fx, fy, fz;
    GetCameraForward(fx, fy, fz);
    const LVector eye = { static_cast<s32>(g_camera.x), static_cast<s32>(g_camera.y), static_cast<s32>(g_camera.z) };
    const LVector target = { static_cast<s32>(g_camera.x + fx * 4096.0f), static_cast<s32>(g_camera.y + fy * 4096.0f),
                             static_cast<s32>(g_camera.z + fz * 4096.0f) };
    camera.ThreeChanApplyExternalPose(eye, target, camera.GetCurFOV(), true);
}
} // namespace

void ApplyEditorPose(Camera& camera) {
    if (!IsEditorCameraActive()) return;
    PoseFromEditorCamera(camera);
}

void UpdateEditorFrame() {
    if (!IsEditorCameraActive()) return;
    Camera* camera = g_display ? g_display->GetCamera() : nullptr;
    if (!camera) return;
    PoseFromEditorCamera(*camera);
    camera->Update();
}


// ---- bounds ----------------------------------------------------------------

bool GetObjectBounds(const WDBParameterObject& object, LVector& outMin, LVector& outMax) {
    const f32 up = g_camera.upSign;
    if (Thing* thing = FindLiveThing(object)) {
        const LVector& p = thing->pos;
        const u16 type = thing->thingType;
        if (type <= 28u) {
            // Humanoid: upright box from the feet.
            const s32 r = (thing->collisionRadius != INVALID_HANDLE && thing->collisionRadius > 0)
                ? std::max<s32>(thing->collisionRadius, 90) : 120;
            const s32 h = static_cast<s32>(up * 720.0f);
            outMin = { p.x - r, std::min(p.y, p.y + h), p.z - r };
            outMax = { p.x + r, std::max(p.y, p.y + h), p.z + r };
            return true;
        }
        if (const Obstacle* obstacle = dynamic_cast<const Obstacle*>(thing)) {
            const tagCollisionBox& b = obstacle->collBox;
            if (b.minX <= b.maxX && b.minY <= b.maxY && b.minZ <= b.maxZ) {
                outMin = { p.x + b.minX, p.y + b.minY, p.z + b.minZ };
                outMax = { p.x + b.maxX, p.y + b.maxY, p.z + b.maxZ };
                return true;
            }
        }
        const s32 r = (thing->collisionRadius != INVALID_HANDLE && thing->collisionRadius > 0)
            ? std::max<s32>(thing->collisionRadius, 60) : 80;
        outMin = { p.x - r, p.y - r, p.z - r };
        outMax = { p.x + r, p.y + r, p.z + r };
        return true;
    }
    if (IsVolumeLike(object)) {
        const DBVolume* volume = static_cast<const DBVolume*>(object.root);
        outMin = { std::min(volume->bboxMin.x, volume->bboxMax.x), std::min(volume->bboxMin.y, volume->bboxMax.y),
                   std::min(volume->bboxMin.z, volume->bboxMax.z) };
        outMax = { std::max(volume->bboxMin.x, volume->bboxMax.x), std::max(volume->bboxMin.y, volume->bboxMax.y),
                   std::max(volume->bboxMin.z, volume->bboxMax.z) };
        return false;
    }
    const LVector& p = object.root->pos;
    outMin = { p.x - 48, p.y - 48, p.z - 48 };
    outMax = { p.x + 48, p.y + 48, p.z + 48 };
    return false;
}

bool GetObjectCorners(const WDBParameterObject& object, LVector outCorners[8], LVector& outAnchor) {
    auto fill = [&](const LVector& base, s32 x0, s32 x1, s32 y0, s32 y1, s32 z0, s32 z1, s32 angle) {
        const f32 a = static_cast<f32>(angle) * (6.2831853f / 65536.0f);
        const f32 cs = std::cos(a), sn = std::sin(a);
        for (int i = 0; i < 8; ++i) {
            const f32 lx = static_cast<f32>((i & 1) ? x1 : x0);
            const f32 lz = static_cast<f32>((i & 4) ? z1 : z0);
            // Same rotation as Obstacle::FillBoxCentre.
            outCorners[i] = { base.x + static_cast<s32>(cs * lx + sn * lz), base.y + ((i & 2) ? y1 : y0),
                              base.z + static_cast<s32>(-sn * lx + cs * lz) };
        }
    };
    if (Thing* thing = FindLiveThing(object)) {
        // Where the model is drawn (it can differ from the logic position).
        LVector p = thing->pos;
        if (thing->model) {
            const Model* m = static_cast<const Model*>(thing->model);
            if (m->posX != 0 || m->posY != 0 || m->posZ != 0) p = { m->posX, m->posY, m->posZ };
        }
        outAnchor = p;
        if (thing->thingType <= 28u) {
            // Humanoid collision cylinder: radius, lower and upper Y offsets.
            const tagCollisionCylinder& cyl =
                *reinterpret_cast<const tagCollisionCylinder*>(&static_cast<const Humanoid*>(thing)->collBboxMin);
            const s32 r = cyl.radius > 20 ? cyl.radius : 175;
            s32 y0 = cyl.lowerY, y1 = cyl.upperY;
            if (y0 == y1) { y0 = 0; y1 = 768; }
            // Same offsets the game uses for collision.
            fill(p, -r, r, std::min(y0, y1), std::max(y0, y1), -r, r, 0);
            if (std::abs(y1 - y0) < 64) fill(p, -r, r, 0, 768, -r, r, 0);
            return true;
        }
        if (const Obstacle* obstacle = dynamic_cast<const Obstacle*>(thing)) {
            const tagCollisionBox& b = obstacle->collBox;
            if (b.minX <= b.maxX && b.minY <= b.maxY && b.minZ <= b.maxZ) {
                fill(p, b.minX, b.maxX, b.minY, b.maxY, b.minZ, b.maxZ, thing->orientation.y);
                return true;
            }
        }
        const s32 r = (thing->collisionRadius != INVALID_HANDLE && thing->collisionRadius > 0)
            ? std::max<s32>(thing->collisionRadius, 60) : 80;
        fill(p, -r, r, -r, r, -r, r, 0);
        return true;
    }
    outAnchor = object.root->pos;
    LVector lo, hi;
    const bool model = GetObjectBounds(object, lo, hi);
    fill({ 0, 0, 0 }, lo.x, hi.x, lo.y, hi.y, lo.z, hi.z, 0);
    return model;
}

// ---- whole-game templates --------------------------------------------------

namespace {

struct StreamEntry {
    char magic[4];
    u32 size;
    u32 offset;
};

std::vector<StreamEntry> ParseStream(const u8* data, u32 dataSize) {
    std::vector<StreamEntry> result;
    if (dataSize < 4) return result;
    const u32 count = (u32)data[0] << 24 | (u32)data[1] << 16 | (u32)data[2] << 8 | data[3];
    u32 pos = 4;
    for (u32 i = 0; i < count && pos + 16 <= dataSize; ++i) {
        StreamEntry e;
        std::memcpy(e.magic, data + pos, 4);
        e.size = (u32)data[pos + 4] << 24 | (u32)data[pos + 5] << 16 | (u32)data[pos + 6] << 8 | data[pos + 7];
        e.offset = (u32)data[pos + 8] << 24 | (u32)data[pos + 9] << 16 | (u32)data[pos + 10] << 8 | data[pos + 11];
        const u32 extra = (u32)data[pos + 12] << 24 | (u32)data[pos + 13] << 16 | (u32)data[pos + 14] << 8 | data[pos + 15];
        pos += 16;
        if (extra > 0) pos += (extra + 3) & ~3u;
        if (static_cast<u64>(e.offset) + e.size <= dataSize) result.push_back(e);
    }
    return result;
}

std::vector<Database*> g_templateDatabases; // kept for the whole session
std::vector<GlobalTemplate> g_templates;
bool g_templatesLoaded = false;

bool IsHumanoidRoot(const DBRoot* root) {
    return root && root->type == 6 && root->subType >= 1 && root->subType <= 28;
}

std::string AttribString(const DBRoot* root, u32 id) {
    const DBAttrib* attrib = root ? root->FindAttrib(id) : nullptr;
    return (attrib && attrib->type == 0 && attrib->strValue) ? attrib->strValue : "";
}

// Name of the active zone (volume subtype 300) of the current level around pos.
std::string ZoneAround(const LVector& pos) {
    std::string best;
    s64 bestDistance = INT64_MAX;
    for (const WDBParameterObject& object : CollectLiveObjects()) {
        if (!IsKind(object, "volume") || object.root->subType != 300) continue;
        const DBVolume* v = static_cast<const DBVolume*>(object.root);
        const s32 x0 = std::min(v->bboxMin.x, v->bboxMax.x), x1 = std::max(v->bboxMin.x, v->bboxMax.x);
        const s32 y0 = std::min(v->bboxMin.y, v->bboxMax.y), y1 = std::max(v->bboxMin.y, v->bboxMax.y);
        const s32 z0 = std::min(v->bboxMin.z, v->bboxMax.z), z1 = std::max(v->bboxMin.z, v->bboxMax.z);
        if (pos.x >= x0 && pos.x <= x1 && pos.y >= y0 && pos.y <= y1 && pos.z >= z0 && pos.z <= z1) {
            return object.root->GetName();
        }
        const s64 dx = (x0 + x1) / 2 - pos.x, dz = (z0 + z1) / 2 - pos.z;
        const s64 d = dx * dx + dz * dz;
        if (d < bestDistance) {
            bestDistance = d;
            best = object.root->GetName();
        }
    }
    return best;
}

// A copied character keeps working in another place: attach it to the zone
// around it and drop references to objects that may not exist here.
void FixUpCharacter(const WDBParameterObject& created, bool foreign) {
    DBRoot* root = created.root;
    if (!IsHumanoidRoot(root)) return;
    const std::string zone = ZoneAround(root->pos);
    for (u32 i = 0; i < root->attribCount; ++i) {
        DBAttrib& attrib = root->attribs[i];
        if (attrib.type != 0) continue;
        if (attrib.id == 0x0E && !zone.empty()) SetAttributeString(root, i, zone.c_str());
        else if (attrib.id == 0x1C && foreign) SetAttributeString(root, i, "");
    }
}

} // namespace

const std::vector<GlobalTemplate>& GetGlobalTemplates() {
    if (g_templatesLoaded) return g_templates;
    g_templatesLoaded = true;

    std::map<std::string, size_t> byKey;
    for (u32 file = 0; file < 40; ++file) {
        char path[64];
        std::snprintf(path, sizeof(path), "RTARGET/LEV%02u.LCF", static_cast<unsigned>(file));
        auto bytes = p3d::io::ReadFile(p3d::io::ResolvePath(path));
        if (!bytes || bytes->empty()) continue;
        const u8* data = bytes->data();
        const u32 size = static_cast<u32>(bytes->size());

        for (const StreamEntry& entry : ParseStream(data, size)) {
            if (std::memcmp(entry.magic, ".WDB", 4) != 0) continue;
            // Database's constructor makes itself the global database: keep the
            // game's one.
            Database* const gameDatabase = g_database;
            std::unique_ptr<Database> database = std::make_unique<Database>();
            g_database = gameDatabase;
            database->Scan(data + entry.offset, entry.size);

            std::map<u16, u32> typeCount;
            const std::vector<WDBParameterObject> objects = CollectWDBParameterObjects(database.get());
            for (const WDBParameterObject& object : objects) {
                if (IsHumanoidRoot(object.root)) ++typeCount[object.root->subType];
            }
            bool used = false;
            for (const WDBParameterObject& object : objects) {
                if (!IsHumanoidRoot(object.root)) continue;
                GlobalTemplate tmpl;
                tmpl.thingType = object.root->subType;
                tmpl.character = g_charNameTable[tmpl.thingType];
                tmpl.variant = AttribString(object.root, 0x0C);
                tmpl.label = tmpl.variant.empty() ? tmpl.character : tmpl.character + " / " + tmpl.variant;
                tmpl.levelFile = file;
                tmpl.likelyBoss = typeCount[tmpl.thingType] <= 1;
                tmpl.kind = object.kind;
                tmpl.root = object.root;
                const std::string key = tmpl.label;
                auto found = byKey.find(key);
                if (found == byKey.end()) {
                    byKey[key] = g_templates.size();
                    g_templates.push_back(tmpl);
                    used = true;
                }
                else if (g_templates[found->second].likelyBoss && !tmpl.likelyBoss) {
                    g_templates[found->second] = tmpl; // prefer a regular-enemy copy
                    used = true;
                }
            }
            if (used) g_templateDatabases.push_back(database.release());
            else {
                Database* const keep = g_database;
                database.reset();
                g_database = keep;
            }
        }
    }
    std::sort(g_templates.begin(), g_templates.end(),
              [](const GlobalTemplate& a, const GlobalTemplate& b) { return a.label < b.label; });
    LOG("[3EChanLevelEditor] %zu character templates from all levels", g_templates.size());
    return g_templates;
}

bool AddFromTemplate(const GlobalTemplate& tmpl, const LVector& pos, WDBParameterObject& outCreated) {
    if (!tmpl.root || !CloneRoot(tmpl.kind, tmpl.root, pos, outCreated)) return false;
    FixUpCharacter(outCreated, true);
    return true;
}

bool AddCopyOf(const WDBParameterObject& object, const LVector& pos, WDBParameterObject& outCreated) {
    if (!DuplicateObject(object, pos, outCreated)) return false;
    FixUpCharacter(outCreated, false);
    return true;
}

bool BuildSampleLevel(std::string& message) {
    if (!HasCapture() || !CaptureMatchesWorld()) {
        message = "Load a level first.";
        return false;
    }
    // Centre: Jackie's start point in this level part, else where Jackie is.
    LVector centre = GetJackiePosition();
    bool haveCentre = Player::s_player != nullptr;
    std::vector<WDBParameterObject> pickups;
    for (const WDBParameterObject& object : CollectLiveObjects()) {
        if (object.root->type == 6 && object.root->subType == AITypes::TT_PLAYER) {
            centre = object.root->pos;
            haveCentre = true;
        }
        if (GetCategory(object) == Category::Pickup && CanDuplicate(object) && pickups.size() < 4) {
            pickups.push_back(object);
        }
    }
    if (!haveCentre) {
        message = "Jackie's start point was not found.";
        return false;
    }

    // Different regular characters from the whole game.
    std::vector<const GlobalTemplate*> picks;
    std::map<u16, bool> usedTypes;
    for (const GlobalTemplate& tmpl : GetGlobalTemplates()) {
        if (tmpl.likelyBoss || tmpl.thingType == AITypes::TT_PLAYER || usedTypes[tmpl.thingType]) continue;
        usedTypes[tmpl.thingType] = true;
        picks.push_back(&tmpl);
        if (picks.size() >= 8) break;
    }
    if (picks.empty()) {
        message = "No characters were found in the level files.";
        return false;
    }

    u32 added = 0;
    for (size_t i = 0; i < picks.size(); ++i) {
        const f32 angle = 6.2831853f * static_cast<f32>(i) / static_cast<f32>(picks.size());
        const LVector pos = { centre.x + static_cast<s32>(std::sin(angle) * 900.0f), centre.y,
                              centre.z + static_cast<s32>(std::cos(angle) * 900.0f) };
        WDBParameterObject created;
        if (AddFromTemplate(*picks[i], pos, created)) ++added;
    }
    for (size_t i = 0; i < pickups.size(); ++i) {
        const f32 angle = 0.7f + 6.2831853f * static_cast<f32>(i) / static_cast<f32>(pickups.size());
        const LVector pos = { centre.x + static_cast<s32>(std::sin(angle) * 400.0f), pickups[i].root->pos.y,
                              centre.z + static_cast<s32>(std::cos(angle) * 400.0f) };
        WDBParameterObject created;
        if (AddCopyOf(pickups[i], pos, created)) ++added;
    }

    std::string path, error;
    u32 count = 0;
    if (!SaveMod("3EChanArena", path, count, error)) {
        message = error;
        return false;
    }
    SetProject("3EChanArena");
    ReloadCurrentPetal();
    message = "Sample level created: " + std::to_string(added) + " new objects saved to " + path;
    return true;
}


bool BuildEmptyLevel(const std::string& modName, std::string& message) {
    if (!HasCapture() || !CaptureMatchesWorld()) {
        message = "Load a level first.";
        return false;
    }
    if (!IsValidModName(modName)) {
        message = "Invalid level name (letters, numbers, - and _ only).";
        return false;
    }
    u32 removed = 0;
    for (const WDBParameterObject& object : CollectLiveObjects()) {
        const Category category = GetCategory(object);
        if (category != Category::Enemy && category != Category::Boss && category != Category::Generator
            && category != Category::Pickup) {
            continue;
        }
        if (!CanDelete(object) || IsDeleted(object)) continue;
        DeleteObject(object);
        ++removed;
    }
    std::string path, error;
    u32 count = 0;
    if (!SaveMod(modName, path, count, error)) {
        message = error;
        return false;
    }
    g_undo.clear();
    g_redo.clear();
    SetProject(modName);
    ReloadCurrentPetal();
    message = std::to_string(removed);
    return true;
}

bool RestoreOriginal(const std::string& modName, bool wholeMod, std::string& message) {
    if (!HasCapture() || !CaptureMatchesWorld()) {
        message = "Load a level first.";
        return false;
    }
    if (IsValidModName(modName)) {
        std::error_code ec;
        if (wholeMod) std::filesystem::remove_all(std::filesystem::path(std::string(kEditorDir) + "/" + modName), ec);
        else std::filesystem::remove(std::filesystem::path(BuildModFilePath(modName)), ec);
#ifdef MOD_LOADER
        ModLoader::Instance().Reload();
#endif
    }
    g_undo.clear();
    g_redo.clear();
    if (!ReloadCurrentPetal()) {
        message = "The level could not be reloaded now.";
        return false;
    }
    return true;
}


// ---- editing folder (staging) and export ----------------------------------

void SetEditingSession(bool active) {
    g_editingSession = active;
}

bool IsEditingSession() {
    return g_editingSession;
}

void SetProject(const std::string& name) {
    if (IsValidModName(name)) g_project = name;
}

const std::string& GetProject() {
    return g_project;
}

bool ApplyStagingOverride(Database* database, s32 levelID, u32 petalIndex) {
    if (!g_editingSession || !database || !IsValidModName(g_project)) return false;
    char relative[96];
    std::snprintf(relative, sizeof(relative), "levels/lev%02d/parameters_petal%02u.json", levelID, petalIndex);
    const std::string path = std::string(kEditorDir) + "/" + g_project + "/" + relative;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(std::filesystem::path(path), ec)) return false;
    LOG("[3EChanLevelEditor] Editing session: using %s instead of mods", path.c_str());
    ApplyWDBParameterOverrides(database, path.c_str());
    return true;
}

std::vector<std::string> ListProjects() {
    std::vector<std::string> names;
    std::error_code ec;
    if (!std::filesystem::is_directory(std::filesystem::path(kEditorDir), ec)) return names;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(kEditorDir), ec)) {
        if (entry.is_directory(ec)) names.push_back(entry.path().filename().string());
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool ExportProject(const std::string& name, std::string& message) {
    if (!IsValidModName(name)) {
        message = "Invalid project name.";
        return false;
    }
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path source = fs::path(kEditorDir) / name / "levels";
    if (!fs::is_directory(source, ec)) {
        message = "Nothing saved in this project yet.";
        return false;
    }
    const fs::path target = fs::path(apppaths::kModsDir) / name / "levels";
    fs::remove_all(target, ec); // the mod becomes exactly the project
    fs::create_directories(target, ec);
    fs::copy(source, target, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec) {
        message = ec.message();
        return false;
    }
#ifdef MOD_LOADER
    ModLoader::Instance().Reload();
#endif
    message = (fs::path(apppaths::kModsDir) / name).generic_string();
    return true;
}

bool OpenModInProject(const std::string& name, std::string& message) {
    if (!IsValidModName(name)) {
        message = "Invalid project name.";
        return false;
    }
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path project = fs::path(kEditorDir) / name;
    if (!fs::exists(project / "levels", ec)) {
        const fs::path mod = fs::path(apppaths::kModsDir) / name / "levels";
        fs::create_directories(project, ec);
        if (fs::is_directory(mod, ec)) fs::copy(mod, project / "levels", fs::copy_options::recursive, ec);
    }
    SetProject(name);
    return !ec;
}


void RespawnLive(const WDBParameterObject& object) {
    if (!object.root) return;
    Thing* live = FindLiveThing(object);
    if (!live || live == Player::s_player) return; // only rebuild what the game is running
    KillLive(live);
    if (object.root->type != kDeletedMarker) SpawnLive(object);
}

bool CaptureIsStale() {
    if (!g_game) return false;
    World* world = g_game->GetWorld();
    if (!world || !g_database) return false;
    if (g_game->GetState() != GameState::Play) return false;
    if (!g_capture.valid) return true;
    if (world->GetCurLevelID() != g_capture.levelID || world->GetCurrentPetalIndex() != g_capture.petalIndex) return true;
    // A full level load closes the database after building the level (as the
    // PSX did); only a part reload keeps it. Fewer live objects than captured
    // means the editor has nothing to edit until the part is reloaded.
    return CollectWDBParameterObjects(g_database).size() < g_capture.objects.size();
}


LVector GetJackiePosition() {
    Player* player = Player::s_player;
    if (!player) return {};
    // Where Jackie is drawn, which is the space level objects are placed in.
    if (player->model) {
        const Model* m = static_cast<const Model*>(player->model);
        if (m->posX != 0 || m->posY != 0 || m->posZ != 0) return { m->posX, m->posY, m->posZ };
    }
    return player->pos;
}


// ---- view mode -----------------------------------------------------------------

namespace {
bool g_freeze = true;
}

void SetFreeze(bool freeze) {
    g_freeze = freeze;
}

bool IsFreezeEnabled() {
    return g_freeze;
}

bool IsSimulationFrozen() {
    return g_freeze && IsEditorCameraActive();
}

// ---- scenario --------------------------------------------------------------------

bool IsCharacter(const WDBParameterObject& object) {
    const Category category = GetCategory(object);
    return category == Category::Enemy || category == Category::Boss;
}

bool HasVisibleModel(const WDBParameterObject& object) {
    const Thing* thing = FindLiveThing(object);
    return thing && thing->model;
}

LVector GetObjectCentre(const WDBParameterObject& object) {
    if (!object.root) return {};
    if (IsVolumeLike(object) && !FindLiveThing(object)) {
        const DBVolume* volume = static_cast<const DBVolume*>(object.root);
        return { (volume->bboxMin.x + volume->bboxMax.x) / 2, (volume->bboxMin.y + volume->bboxMax.y) / 2,
                 (volume->bboxMin.z + volume->bboxMax.z) / 2 };
    }
    LVector corners[8], anchor;
    GetObjectCorners(object, corners, anchor);
    LVector c = {};
    for (const LVector& p : corners) { c.x += p.x / 8; c.y += p.y / 8; c.z += p.z / 8; }
    return c;
}

u32 GetGeneratedType(const WDBParameterObject& object) {
    const DBRoot* root = object.root;
    if (!root || root->type != 6 || root->subType != AITypes::TT_ENEMYGENERATOR) return 0;
    u32 value = 0;
    return root->FindAttribValue(6, &value) ? value : 0;
}

namespace {
bool IsFightZone(const WDBParameterObject& object) {
    return IsVolumeLike(object) && object.root->subType == 300;
}

bool BoxContains(const DBVolume* volume, const LVector& p) {
    const s32 x0 = std::min(volume->bboxMin.x, volume->bboxMax.x), x1 = std::max(volume->bboxMin.x, volume->bboxMax.x);
    const s32 y0 = std::min(volume->bboxMin.y, volume->bboxMax.y), y1 = std::max(volume->bboxMin.y, volume->bboxMax.y);
    const s32 z0 = std::min(volume->bboxMin.z, volume->bboxMax.z), z1 = std::max(volume->bboxMin.z, volume->bboxMax.z);
    return p.x >= x0 && p.x <= x1 && p.y >= y0 - 256 && p.y <= y1 + 256 && p.z >= z0 && p.z <= z1;
}

LinkKind ClassifyLink(const WDBParameterObject& object, u32 attribId) {
    const DBRoot* root = object.root;
    if (IsVolumeLike(object) && root->subType == 301 && attribId == 4) return LinkKind::SubZone;
    if (root->type != 6) return LinkKind::Other;
    const u16 sub = root->subType;
    if (IsCharacter(object) && attribId == 14) return LinkKind::Zone;
    if (IsCharacter(object) && attribId == 33) return LinkKind::SubZone;
    if (sub == AITypes::TT_DOOR) {
        if (attribId == 8) return LinkKind::DoorUnlock;
        if (attribId == 10) return LinkKind::DoorTarget;
    }
    if (sub == AITypes::TT_TRIGGERTHING && attribId == 6) return LinkKind::TriggerTarget;
    if (sub == AITypes::TT_ENEMYGENERATOR) {
        if (attribId == 10) return LinkKind::GeneratorZone;
        if (attribId == 11) return LinkKind::GeneratorSpawn;
    }
    if (sub == AITypes::TT_TELEPORTER && attribId == 6) return LinkKind::Teleport;
    if (sub == 469 && attribId == 7) return LinkKind::Teleport;
    return LinkKind::Other;
}
} // namespace

std::vector<ScenarioLink> BuildScenarioLinks(const std::vector<WDBParameterObject>& objects) {
    std::vector<ScenarioLink> links;
    std::unordered_multimap<u32, int> byName;
    for (int i = 0; i < static_cast<int>(objects.size()); ++i) {
        const DBRoot* root = objects[i].root;
        if (!root || root->type == kDeletedMarker || !root->GetName() || !root->GetName()[0]) continue;
        byName.emplace(p3dHash(root->GetName()), i);
    }
    for (int i = 0; i < static_cast<int>(objects.size()); ++i) {
        const WDBParameterObject& object = objects[i];
        const DBRoot* root = object.root;
        if (!root || root->type == kDeletedMarker) continue;
        bool hasZone = false;
        for (u32 a = 0; a < root->attribCount; ++a) {
            const DBAttrib& attrib = root->attribs[a];
            if (attrib.type != 0 || !attrib.strValue || !attrib.strValue[0]) continue;
            // Model and character-variant names are not links.
            if (root->type == 6 && (attrib.id == 5 || attrib.id == 12 || (attrib.id == 11 && root->subType == AITypes::TT_DOOR))) continue;
            const LinkKind kind = ClassifyLink(object, attrib.id);
            const std::string list = attrib.strValue;
            size_t start = 0;
            int added = 0;
            while (start <= list.size() && added < 32) {
                size_t end = list.find(',', start);
                if (end == std::string::npos) end = list.size();
                std::string token = list.substr(start, end - start);
                while (!token.empty() && token.front() == ' ') token.erase(token.begin());
                while (!token.empty() && token.back() == ' ') token.pop_back();
                if (!token.empty()) {
                    const auto range = byName.equal_range(p3dHash(token.c_str()));
                    for (auto it = range.first; it != range.second; ++it) {
                        if (it->second == i) continue;
                        links.push_back({ i, it->second, kind, attrib.id, false });
                        if (kind == LinkKind::Zone) hasZone = true;
                        ++added;
                    }
                }
                start = end + 1;
            }
        }
        // A character without a zone attribute fights in the zone it stands in.
        if (IsCharacter(object) && !hasZone) {
            for (int z = 0; z < static_cast<int>(objects.size()); ++z) {
                if (!IsFightZone(objects[z]) || objects[z].root->type == kDeletedMarker) continue;
                if (BoxContains(static_cast<const DBVolume*>(objects[z].root), root->pos)) {
                    links.push_back({ i, z, LinkKind::Zone, 0, true });
                    break;
                }
            }
        }
    }
    return links;
}

// ---- rotate / resize -------------------------------------------------------------

s32 GetYaw(const WDBParameterObject& object) {
    return object.root ? (object.root->field44 & 0xFFFF) : 0;
}

void SetYaw(const WDBParameterObject& object, s32 yaw) {
    if (!object.root) return;
    object.root->field44 = yaw & 0xFFFF;
    if (Thing* thing = FindLiveThing(object)) {
        thing->orientation.y = static_cast<s16>(yaw & 0xFFFF);
        if (thing->thingType <= 28u) static_cast<Humanoid*>(thing)->spawnOrientation.y = static_cast<s16>(yaw & 0xFFFF);
        thing->UpdatePosition();
    }
}

bool CanResize(const WDBParameterObject& object) {
    return object.root && (IsVolumeLike(object) || IsKind(object, "sphere"));
}

bool GetHalfSize(const WDBParameterObject& object, LVector& outHalf) {
    if (!CanResize(object)) return false;
    if (IsKind(object, "sphere")) {
        const s32 r = static_cast<const DBSphere*>(object.root)->radius;
        outHalf = { r, r, r };
        return true;
    }
    const DBVolume* volume = static_cast<const DBVolume*>(object.root);
    outHalf = { std::abs(volume->bboxMax.x - volume->bboxMin.x) / 2, std::abs(volume->bboxMax.y - volume->bboxMin.y) / 2,
                std::abs(volume->bboxMax.z - volume->bboxMin.z) / 2 };
    return true;
}

void SetHalfSize(const WDBParameterObject& object, const LVector& half) {
    if (!CanResize(object)) return;
    if (IsKind(object, "sphere")) {
        static_cast<DBSphere*>(object.root)->radius = std::max<s32>(half.x, 16);
        return;
    }
    DBVolume* volume = static_cast<DBVolume*>(object.root);
    const LVector c = { (volume->bboxMin.x + volume->bboxMax.x) / 2, (volume->bboxMin.y + volume->bboxMax.y) / 2,
                        (volume->bboxMin.z + volume->bboxMax.z) / 2 };
    const LVector h = { std::max<s32>(half.x, 16), std::max<s32>(half.y, 16), std::max<s32>(half.z, 16) };
    volume->bboxMin = { c.x - h.x, c.y - h.y, c.z - h.z };
    volume->bboxMax = { c.x + h.x, c.y + h.y, c.z + h.z };
}

// ---- level map -------------------------------------------------------------------

namespace {

std::vector<u32> g_shownBlocks;

const Block* FindBlock(u32 blockNum) {
    if (!g_blockManager) return nullptr;
    for (u32 i = 0; i < g_blockManager->GetNumBlocks(); ++i) {
        const Block* block = g_blockManager->GetBlock(i);
        if (block && block->blockNum == blockNum) return block;
    }
    return nullptr;
}

bool NumericAttrib(const DBRoot* root, u32 id, u32& out) {
    const DBAttrib* attrib = root ? root->FindAttrib(id) : nullptr;
    if (!attrib || attrib->type == 0) return false;
    out = attrib->value;
    return true;
}

} // namespace

bool GetBlockBounds(u32 blockNum, LVector& outMin, LVector& outMax) {
    const Block* block = FindBlock(blockNum);
    if (!block) return false;
    outMin = { block->posX + block->halfExtNegX, block->posY + block->halfExtNegY, block->posZ + block->halfExtNegZ };
    outMax = { block->posX + block->halfExtPosX, block->posY + block->halfExtPosY, block->posZ + block->halfExtPosZ };
    return true;
}

bool GetBlockDrawnBounds(u32 blockNum, LVector& outMin, LVector& outMax) {
    const Block* block = FindBlock(blockNum);
    if (!block) return false;
    if (!block->primGeom) return GetBlockBounds(blockNum, outMin, outMax);
    const tPrimGeom* g = block->primGeom;
    outMin = { block->posX + g->bboxMinX, block->posY + g->bboxMinY, block->posZ + g->bboxMinZ };
    outMax = { block->posX + g->bboxMaxX, block->posY + g->bboxMaxY, block->posZ + g->bboxMaxZ };
    return true;
}

int BlockOfObject(const WDBParameterObject& object) {
    const DBRoot* root = object.root;
    if (!root || !g_blockManager) return -1;
    u32 number = 0;
    if (root->type == 6 && NumericAttrib(root, 15, number) && FindBlock(number)) return static_cast<int>(number);
    const LVector p = GetObjectCentre(object);
    int best = -1;
    double bestScore = 0.0;
    for (u32 i = 0; i < g_blockManager->GetNumBlocks(); ++i) {
        const Block* block = g_blockManager->GetBlock(i);
        if (!block) continue;
        LVector lo, hi;
        GetBlockBounds(block->blockNum, lo, hi);
        const double dx = std::max<double>({ 0.0, static_cast<double>(lo.x) - p.x, static_cast<double>(p.x) - hi.x });
        const double dy = std::max<double>({ 0.0, static_cast<double>(lo.y) - p.y, static_cast<double>(p.y) - hi.y });
        const double dz = std::max<double>({ 0.0, static_cast<double>(lo.z) - p.z, static_cast<double>(p.z) - hi.z });
        const double outside = dx * dx + dy * dy + dz * dz;
        // Inside wins; among blocks that hold it, the smallest one.
        const double volume = (static_cast<double>(hi.x) - lo.x) * (static_cast<double>(hi.z) - lo.z);
        const double score = outside > 0.0 ? 1e30 + outside : volume;
        if (best < 0 || score < bestScore) { best = block->blockNum; bestScore = score; }
    }
    return (bestScore >= 1e30 && bestScore - 1e30 > 4096.0 * 4096.0) ? -1 : best;
}

std::vector<LevelScene> BuildScenes(const std::vector<WDBParameterObject>& objects,
                                    const std::vector<ScenarioLink>& links) {
    std::vector<LevelScene> scenes;
    if (!g_blockManager || g_blockManager->GetNumBlocks() == 0) return scenes;

    // Teleporters: where they stand and where they lead.
    std::vector<SceneExit> exits;
    for (int i = 0; i < static_cast<int>(objects.size()); ++i) {
        const DBRoot* root = objects[i].root;
        if (!root || root->type != 6 || root->subType != AITypes::TT_TELEPORTER) continue;
        SceneExit exit;
        exit.teleporter = i;
        const int from = BlockOfObject(objects[i]);
        if (from < 0) continue;
        exit.fromBlock = static_cast<u32>(from);
        for (const ScenarioLink& link : links) {
            if (link.from == i && link.kind == LinkKind::Teleport) exit.target = link.to;
            if (link.to == i && link.kind == LinkKind::DoorTarget) exit.door = link.from;
            if (link.to == i && link.kind == LinkKind::TriggerTarget) exit.trigger = link.from;
        }
        if (exit.target < 0) continue;
        u32 number = 0;
        if (NumericAttrib(objects[exit.target].root, 15, number) && FindBlock(number)) exit.toBlock = number;
        else {
            const int to = BlockOfObject(objects[exit.target]);
            if (to < 0) continue;
            exit.toBlock = static_cast<u32>(to);
        }
        if (exit.door >= 0) {
            for (const ScenarioLink& link : links) {
                if (link.from == exit.door && link.kind == LinkKind::DoorUnlock) { exit.zone = link.to; break; }
            }
        }
        exits.push_back(exit);
    }

    // Blocks in chain order: start at the lowest block nobody leads to, follow
    // GetNextBlockNumber; blocks left over start their own chain.
    std::vector<u32> order;
    std::map<u32, bool> visited;
    std::vector<u32> numbers;
    for (u32 i = 0; i < g_blockManager->GetNumBlocks(); ++i) {
        if (const Block* block = g_blockManager->GetBlock(i)) numbers.push_back(block->blockNum);
    }
    std::sort(numbers.begin(), numbers.end());
    std::map<u32, bool> chainStart;
    for (u32 number : numbers) {
        if (visited[number]) continue;
        chainStart[number] = true;
        for (const Block* block = FindBlock(number); block && !visited[block->blockNum];
             block = FindBlock(block->GetNextBlockNumber())) {
            visited[block->blockNum] = true;
            order.push_back(block->blockNum);
        }
    }

    // A scene starts at the start of a chain and where a teleporter lands.
    std::map<u32, bool> landing;
    for (const SceneExit& exit : exits) landing[exit.toBlock] = true;
    std::map<u32, int> sceneOfBlock;
    for (u32 number : order) {
        if (scenes.empty() || chainStart[number] || landing[number]) scenes.emplace_back();
        scenes.back().blocks.push_back(number);
        sceneOfBlock[number] = static_cast<int>(scenes.size()) - 1;
    }

    for (SceneExit& exit : exits) {
        const auto from = sceneOfBlock.find(exit.fromBlock);
        const auto to = sceneOfBlock.find(exit.toBlock);
        if (from == sceneOfBlock.end() || to == sceneOfBlock.end()) continue;
        exit.toScene = to->second;
        scenes[from->second].exits.push_back(exit);
    }

    // Number the scenes in play order: from the first one through its exits.
    std::vector<int> playOrder;
    std::vector<bool> placed(scenes.size(), false);
    for (size_t seed = 0; seed < scenes.size(); ++seed) {
        if (placed[seed]) continue;
        std::vector<int> queue{ static_cast<int>(seed) };
        placed[seed] = true;
        for (size_t q = 0; q < queue.size(); ++q) {
            playOrder.push_back(queue[q]);
            for (const SceneExit& exit : scenes[queue[q]].exits) {
                if (exit.toScene >= 0 && !placed[exit.toScene]) { placed[exit.toScene] = true; queue.push_back(exit.toScene); }
            }
        }
    }
    std::vector<int> newIndex(scenes.size());
    for (size_t i = 0; i < playOrder.size(); ++i) newIndex[playOrder[i]] = static_cast<int>(i);
    std::vector<LevelScene> sorted(scenes.size());
    for (size_t i = 0; i < scenes.size(); ++i) {
        LevelScene& scene = sorted[newIndex[i]];
        scene = std::move(scenes[i]);
        for (SceneExit& exit : scene.exits) exit.toScene = newIndex[exit.toScene];
    }
    for (u32 number : order) sceneOfBlock[number] = newIndex[sceneOfBlock[number]];
    scenes = std::move(sorted);

    for (size_t s = 0; s < scenes.size(); ++s) {
        LevelScene& scene = scenes[s];
        bool first = true;
        for (u32 number : scene.blocks) {
            LVector lo, hi;
            if (!GetBlockDrawnBounds(number, lo, hi)) continue;
            if (first) { scene.min = lo; scene.max = hi; first = false; continue; }
            scene.min = { std::min(scene.min.x, lo.x), std::min(scene.min.y, lo.y), std::min(scene.min.z, lo.z) };
            scene.max = { std::max(scene.max.x, hi.x), std::max(scene.max.y, hi.y), std::max(scene.max.z, hi.z) };
        }
        for (const SceneExit& exit : scene.exits) {
            if (exit.toScene >= 0) scenes[exit.toScene].entries.push_back(static_cast<int>(s));
        }
    }
    for (int i = 0; i < static_cast<int>(objects.size()); ++i) {
        const DBRoot* root = objects[i].root;
        if (!root || root->type == kDeletedMarker) continue;
        const int block = BlockOfObject(objects[i]);
        if (block < 0) continue;
        const auto it = sceneOfBlock.find(static_cast<u32>(block));
        if (it == sceneOfBlock.end()) continue;
        LevelScene& scene = scenes[it->second];
        scene.objects.push_back(i);
        const Category category = GetCategory(objects[i]);
        if (category == Category::Enemy || category == Category::Boss) ++scene.enemies;
        if (IsFightZone(objects[i])) ++scene.zones;
    }
    return scenes;
}

void SetShownBlocks(const std::vector<u32>& blocks) {
    g_shownBlocks = blocks;
}

bool HasShownBlocks() {
    return !g_shownBlocks.empty();
}

bool IsBlockShown(u32 blockNum) {
    return g_shownBlocks.empty() || std::find(g_shownBlocks.begin(), g_shownBlocks.end(), blockNum) != g_shownBlocks.end();
}

}
