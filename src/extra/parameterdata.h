#pragma once

#include "core.h"
#include "gen/config.h"
#include <string>
#include <vector>

class Database;
struct DBRoot;

// One editable WDB object with its stable identity (kind, name, ordinal).
struct WDBParameterObject {
    const char* kind = nullptr;
    DBRoot* root = nullptr;
    u32 ordinal = 0;
};

// Shared with the 3EChan level editor so saved files use the exact exporter format.
std::vector<WDBParameterObject> CollectWDBParameterObjects(Database* database);
std::string SerializeWDBParameterObject(const WDBParameterObject& object);
u32 ComputeWDBParameterFingerprint(Database* database);

// WDB <-> typed JSON bridge used by the DebugUI exporter and mod loader.
// JSON represents real editable game data; it is not an asset manifest.
bool ExportWDBParameters(const u8* data, u32 size, const std::string& outputPath);

#ifdef MOD_LOADER
bool ApplyWDBParameterOverrides(Database* database, const char* jsonPath);
bool VerifyWDBParameterRoundTrip(const u8* data, u32 size, const char* jsonPath);
#endif
