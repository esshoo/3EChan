#include "extra/threechan_leveleditor.h"

#include "gen/database.h"
#include "gen/game.h"
#include "gen/world.h"
#include "extra/modloader.h"
#include "pc/apppaths.h"
#include "pc/log.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>

namespace {

struct OriginalAttribute {
    u16 id = 0;
    u16 type = 0;
    u32 value = 0;
    std::string text;
};

struct OriginalObject {
    std::string serialized;
    u16 type = 0;
    u16 subType = 0;
    LVector pos = {};
    s32 field40 = 0;
    s32 field44 = 0;
    s32 field48 = 0;
    std::vector<OriginalAttribute> attributes;
    s32 radius = 0;
    LVector boundsMin = {};
    LVector boundsMax = {};
};

struct Capture {
    bool valid = false;
    s32 levelID = -1;
    u32 petalIndex = 0;
    u32 fingerprint = 0;
    std::unordered_map<std::string, OriginalObject> objects;
};

Capture g_capture;

bool IsKind(const WDBParameterObject& object, const char* kind) {
    return object.kind && std::strcmp(object.kind, kind) == 0;
}

std::string Identity(const WDBParameterObject& object) {
    std::string key = object.kind ? object.kind : "";
    key += '\n';
    key += object.root ? object.root->GetName() : "";
    key += '\n';
    key += std::to_string(object.ordinal);
    return key;
}

OriginalObject CaptureObject(const WDBParameterObject& object) {
    OriginalObject original;
    const DBRoot* root = object.root;
    original.serialized = SerializeWDBParameterObject(object);
    original.type = root->type;
    original.subType = root->subType;
    original.pos = root->pos;
    original.field40 = root->field40;
    original.field44 = root->field44;
    original.field48 = root->field48;
    for (u32 i = 0; i < root->attribCount; ++i) {
        const DBAttrib& attrib = root->attribs[i];
        OriginalAttribute copy;
        copy.id = attrib.id;
        copy.type = attrib.type;
        copy.value = attrib.value;
        if (attrib.type == 0 && attrib.strValue) copy.text = attrib.strValue;
        original.attributes.push_back(std::move(copy));
    }
    if (IsKind(object, "sphere")) {
        original.radius = static_cast<const DBSphere*>(root)->radius;
    }
    else if (IsKind(object, "volume") || IsKind(object, "block")) {
        const DBVolume* volume = static_cast<const DBVolume*>(root);
        original.boundsMin = volume->bboxMin;
        original.boundsMax = volume->bboxMax;
    }
    return original;
}

bool CaptureMatchesWorld() {
    if (!g_capture.valid || !g_game) return false;
    World* world = g_game->GetWorld();
    if (!world) return false;
    return world->GetCurLevelID() == g_capture.levelID
        && world->GetCurrentPetalIndex() == g_capture.petalIndex;
}

} // namespace

namespace ThreeChanLevelEditor {

void OnPetalScanned(Database* database, s32 levelID, u32 petalIndex) {
    g_capture = {};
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

bool IsChanged(const WDBParameterObject& object) {
    const auto it = g_capture.objects.find(Identity(object));
    if (it == g_capture.objects.end()) return false;
    return it->second.serialized != SerializeWDBParameterObject(object);
}

u32 CountChanged() {
    u32 count = 0;
    for (const WDBParameterObject& object : CollectLiveObjects()) {
        if (IsChanged(object)) ++count;
    }
    return count;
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
    const auto it = g_capture.objects.find(Identity(object));
    if (it == g_capture.objects.end() || !object.root) return false;

    const OriginalObject& original = it->second;
    DBRoot* root = object.root;
    root->type = original.type;
    root->subType = original.subType;
    root->pos = original.pos;
    root->field40 = original.field40;
    root->field44 = original.field44;
    root->field48 = original.field48;

    for (u32 i = 0; i < root->attribCount && i < original.attributes.size(); ++i) {
        const OriginalAttribute& saved = original.attributes[i];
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

    if (IsKind(object, "sphere")) {
        static_cast<DBSphere*>(root)->radius = original.radius;
    }
    else if (IsKind(object, "volume") || IsKind(object, "block")) {
        DBVolume* volume = static_cast<DBVolume*>(root);
        volume->bboxMin = original.boundsMin;
        volume->bboxMax = original.boundsMax;
    }
    return true;
}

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
    char relative[96];
    std::snprintf(relative, sizeof(relative), "levels/lev%02d/parameters_petal%02u.json",
                  g_capture.levelID, g_capture.petalIndex);
    return std::string(apppaths::kModsDir) + "/" + modName + "/" + relative;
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

    std::vector<std::string> changed;
    for (const WDBParameterObject& object : CollectLiveObjects()) {
        if (IsChanged(object)) changed.push_back(SerializeWDBParameterObject(object));
    }

    const std::filesystem::path path = BuildModFilePath(modName);
    outPath = path.generic_string();
    std::error_code ec;

    if (changed.empty()) {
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
        for (size_t i = 0; i < changed.size(); ++i) {
            out << "    " << changed[i];
            if (i + 1 < changed.size()) out << ',';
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
    outCount = static_cast<u32>(changed.size());
    LOG("[3EChanLevelEditor] Saved %u changed object(s) to %s", outCount, outPath.c_str());
    return true;
}

bool ReloadCurrentPetal() {
    if (!CaptureMatchesWorld()) return false;
    World* world = g_game->GetWorld();
    const GameState state = g_game->GetState();
    if (state != GameState::PrePlay && state != GameState::Play) return false;

    world->SetTargetLevelPetal(world->GetCurrentLevelIndex(), world->GetCurrentPetalIndex());
    world->ResetLevel();
    g_game->SetState(GameState::QueueLevelPetalLoad);
    LOG("[3EChanLevelEditor] Queued reload of level %d petal %u", g_capture.levelID, g_capture.petalIndex);
    return true;
}

}
