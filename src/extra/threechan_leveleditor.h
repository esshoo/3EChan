#pragma once

#include "core.h"
#include "extra/parameterdata.h"

#include <string>
#include <vector>

class Database;

// 3EChan level editor (phase 1): edits the WDB objects of the loaded level
// petal in memory and saves the difference as a drag-and-drop mod
// (~mods/<mod>/levels/levXX/parameters_petalNN.json). The original game files
// are never touched; the mod loader applies the file on the next petal load.
namespace ThreeChanLevelEditor {

// Called by World right after a petal's WDB is scanned and before any mod
// parameter override is applied, so the captured state is the original game data.
void OnPetalScanned(Database* database, s32 levelID, u32 petalIndex);

bool HasCapture();
s32 CapturedLevelID();
u32 CapturedPetalIndex();

// Live objects of the current petal (pointers are valid for this frame only).
std::vector<WDBParameterObject> CollectLiveObjects();

// True when the object differs from the original game data.
bool IsChanged(const WDBParameterObject& object);
u32 CountChanged();

// Restores the editable values (type, subtype, position, fields, attributes,
// radius, bounds) of one object to the original game data.
bool RevertObject(const WDBParameterObject& object);

// Replaces a string attribute value (the database owns attribute strings).
void SetAttributeString(DBRoot* root, u32 attribIndex, const char* value);

bool IsValidModName(const std::string& modName);
std::string BuildModFilePath(const std::string& modName);

// Writes every changed object to the mod file and reloads the mod index.
// Returns false and fills error on failure. When nothing is changed the
// existing file for this petal (if any) is removed so the level is original again.
bool SaveMod(const std::string& modName, std::string& outPath, u32& outCount, std::string& error);

// Queues a reload of the captured level petal so saved changes take effect.
bool ReloadCurrentPetal();

}
