#pragma once
#include "p3d/skeleton.h"

struct CompositeAnimData;

// Parse the P3D stream (0xFF04 container) extracting BOTH textures (to VRAM)
// and skeleton data (returned). Textures are uploaded via World::UploadToVRAM.
// When requested, also preserves the raw character composite animation
// definition from chunk 0x4007. textureScope (e.g. the character name) is used
// to look up mod texture overrides nested under "{textureScope}/{name}".
// 3EChan: characters the level editor adds beyond the 3 PSX NPC slots reuse a
// slot's model copy, so their textures go 256 lines lower in VRAM (the PSX
// framebuffer area, unused on PC) and their polygons point there.
extern s16 g_charVramYShift;
inline u16 CharVramShiftTPage(u16 tpage) {
    return g_charVramYShift ? static_cast<u16>(tpage + ((g_charVramYShift / 256) << 4)) : tpage;
}
inline u16 CharVramShiftCba(u16 cba) {
    return g_charVramYShift ? static_cast<u16>(cba + (static_cast<u16>(g_charVramYShift) << 6)) : cba;
}

STreeData* ParseP3DStreamFull(const u8* data,
                              u32 size,
                              CompositeAnimData** outCompositeAnim = nullptr,
                              u32 expectedCompositeNameUID = 0,
                              const char* textureScope = nullptr);

// Parse the raw tTransformAnim binary blob and apply frame-0 values to skeleton joints.
// PSX: tTranAnimLoader2::Load relocates the blob, then UpdateJoints writes to joints.
// This reads the pre-relocation binary directly and sets rotation/translation on joints.
void ApplyAnimFrame0(STreeData* skeleton, const u8* rawAnimData, u32 rawAnimSize);

struct OriginalSTree;

// Build a combined pddiPrimBuffer from tPrimGeom data using skeleton joint info.
// Transforms vertices into model space using skeleton joint world matrices.
// Stores combined mesh in skeleton->joints[0].meshBuffer.
// Also stores SkinData on OriginalSTree for per-frame CPU skinning.
void BuildPerJointMeshes(OriginalSTree* original, const u8* primGeomData, u32 primGeomSize);
