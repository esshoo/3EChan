#include "pc/threechan_leveleditor_ui.h"
#include "pc/imgui_localization.h"

#include "ai/player.h"
#include "ai/thing.h"
#include "extra/threechan_leveleditor.h"
#include "gen/camera.h"
#include "gen/charmgr.h"
#include "gen/database.h"
#include "gen/display.h"
#include "gen/game.h"
#include "gen/world.h"
#include "extra/modloader.h"
#include "imgui.h"
#include "pc/apppaths.h"

#include <filesystem>
#ifdef _WIN32
// Only ShellExecuteA is needed (open a folder in Explorer); avoid <windows.h>.
extern "C" __declspec(dllimport) void* __stdcall ShellExecuteA(void* hwnd, const char* operation, const char* file,
                                                               const char* parameters, const char* directory, int showCmd);
#pragma comment(lib, "shell32.lib")
#endif
#include "p3d/camera.h"
#include "p3d/context.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace LE = ThreeChanLevelEditor;

namespace {

using ImGuiLocalization::Format;
using ImGuiLocalization::Label;
using ImGuiLocalization::Text;

// ---------------------------------------------------------------- level picker

struct LevelChoice {
    s32 levelID;
    s32 petalIndex;
    const char* label;
};

const LevelChoice kLevels[] = {
    { 1, 0, "Chinatown 1" },  { 1, 1, "Chinatown 2" },  { 1, 2, "Chinatown 3" },  { 11, 0, "Chinatown Boss" },
    { 2, 0, "Waterfront 1" }, { 2, 1, "Waterfront 2" }, { 2, 2, "Waterfront 3" }, { 12, 0, "Waterfront Boss" },
    { 3, 0, "Sewer 1" },      { 3, 1, "Sewer 2" },      { 3, 2, "Sewer 3" },      { 13, 0, "Sewer Boss" },
    { 4, 0, "Roof Top 1" },   { 4, 1, "Roof Top 2" },   { 4, 2, "Roof Top 3" },   { 14, 0, "Roof Top Boss" },
    { 5, 0, "Factory 1" },    { 5, 1, "Factory 2" },    { 5, 2, "Factory 3" },    { 8, 0, "Factory Boss" },
    { 6, 0, "Special Level" },
};

// ---------------------------------------------------------------- editor state

int g_levelChoice = 0;
char g_modName[49] = "3EChanLevels";
char g_search[64] = "";

bool g_hasSelection = false;
std::string g_selKind;
std::string g_selName;
u32 g_selOrdinal = 0;

bool g_showLabels = false;
bool g_showIcons = false;
bool g_showHelp = false;
char g_addSearch[64] = "";
char g_newLevelName[49] = "MyLevel1";
bool g_windowOpen = false;
bool g_pendingNewLevel = false;
int g_pendingChoice = -1;
bool g_restoreWholeMod = false;
// Property-window buttons queue their action; it runs next frame on the same
// path as the keyboard shortcuts (outside any window).
enum class PendingAction { None, Duplicate, Delete, Revert, ToJackie };
PendingAction g_pendingAction = PendingAction::None;
bool g_respawnPending = false; // rebuild the selected object when the edit ends
bool g_dirty = false;            // edits not saved yet
bool g_exitRequested = false;
char g_importPath[260] = "";
char g_newModName[49] = "MyMod";
std::string g_deleteModFolder;
bool g_showZones = true;
bool g_snap = true;
int g_snapSize = 32;
bool g_categoryVisible[11] = { true, true, true, true, true, true, true, true, true, true, true };

enum class DragMode { None, AxisX, AxisY, AxisZ, PlaneXZ, Look, Rotate, ScaleX, ScaleY, ScaleZ, ScaleAll };
DragMode g_drag = DragMode::None;
enum class Tool { Move, Rotate, Scale };
Tool g_tool = Tool::Move;
s32 g_dragStartYaw = 0;
f32 g_dragStartAngle = 0.0f;
f32 g_rotateSign = 1.0f;
LVector g_dragStartHalf = {};
bool g_showLinks = true;     // scenario lines of the selected object
bool g_showAllLinks = false; // every scenario line of the level
bool g_showGhosts = true;    // characters that appear later, drawn as figures
bool g_showScenario = true;  // scenario window
bool g_openSavePopup = false;
char g_saveAsName[49] = "MyLevel2";
std::vector<LE::ScenarioLink> g_links; // this frame
// Level map: the loaded part split into scenes the way the game links them.
std::vector<LE::LevelScene> g_scenes;
std::vector<int> g_objectScene; // object index -> scene (-1: none)
int g_activeScene = -1;
int g_hoverScene = -1;
bool g_isolateScene = false; // draw only the chosen scene
ImVec2 g_dragMouseStart;
LVector g_dragStartPos = {};
ImVec2 g_dragAxisScreen[3];
f32 g_dragAxisLength = 1.0f;

std::string g_status;
bool g_statusIsError = false;
u32 g_cachedChanged = 0;
int g_changedRefreshFrames = 0;

// Screen-space hit data for this frame.
struct Icon {
    LE::Category category;
    ImVec2 screen;
    int index; // into the live list
};

// Editor windows stay inside the game window: a window dragged past its edge
// would otherwise become its own system window and hide behind the game.
void KeepInGameWindow() {
    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
}

void SetStatus(const std::string& message, bool isError) {
    g_status = message;
    g_statusIsError = isError;
}

// Current editing project (folder in ~editor); kept in step with the core.
void SetProjectName(const char* name) {
    std::snprintf(g_modName, sizeof(g_modName), "%s", name);
    LE::SetProject(g_modName);
}

void ExportCurrent() {
    std::string message;
    if (g_dirty) SetStatus(Text("Save first: only saved changes are exported.", "3E_LE_EXPORTSAVEFIRST"), true);
    else if (LE::ExportProject(g_modName, message))
        SetStatus(Format("Exported to %s. It now shows in normal play (Options > Mods).", "3E_LE_EXPORTED", message.c_str()), false);
    else SetStatus(message, true);
}

void MarkChanged() {
    g_changedRefreshFrames = 0;
    g_dirty = true;
}

// Leaving the editor: ask what to do with unsaved edits.
void RequestExit() {
    if (g_dirty) g_exitRequested = true;
    else LE::SetEditorOpen(false);
}

int CategoryIndex(LE::Category category) {
    return static_cast<int>(category);
}

ImU32 CategoryColor(LE::Category category) {
    switch (category) {
        case LE::Category::Player: return IM_COL32(80, 200, 255, 255);
        case LE::Category::Enemy: return IM_COL32(255, 80, 80, 255);
        case LE::Category::Boss: return IM_COL32(200, 40, 200, 255);
        case LE::Category::Generator: return IM_COL32(255, 150, 40, 255);
        case LE::Category::Pickup: return IM_COL32(255, 220, 60, 255);
        case LE::Category::Door: return IM_COL32(160, 110, 60, 255);
        case LE::Category::Interactive: return IM_COL32(90, 220, 120, 255);
        case LE::Category::Zone: return IM_COL32(80, 140, 255, 255);
        case LE::Category::Point: return IM_COL32(200, 200, 200, 255);
        case LE::Category::Mesh: return IM_COL32(150, 230, 230, 255);
        default: return IM_COL32(140, 140, 140, 255);
    }
}

const char* CategoryToken(LE::Category category) {
    switch (category) {
        case LE::Category::Player: return "3E_LE_C_PLAYER";
        case LE::Category::Enemy: return "3E_LE_C_ENEMY";
        case LE::Category::Boss: return "3E_LE_C_BOSS";
        case LE::Category::Generator: return "3E_LE_C_GEN";
        case LE::Category::Pickup: return "3E_LE_C_PICKUP";
        case LE::Category::Door: return "3E_LE_C_DOOR";
        case LE::Category::Interactive: return "3E_LE_C_INTER";
        case LE::Category::Zone: return "3E_LE_C_ZONE";
        case LE::Category::Point: return "3E_LE_C_POINT";
        case LE::Category::Mesh: return "3E_LE_C_MESH";
        default: return "3E_LE_C_OTHER";
    }
}

std::string CategoryLabel(LE::Category category) {
    return Text(LE::GetCategoryName(category), CategoryToken(category));
}

bool IsSelected(const WDBParameterObject& object) {
    return g_hasSelection && g_selKind == object.kind && g_selName == object.root->GetName()
        && g_selOrdinal == object.ordinal;
}

void Select(const WDBParameterObject& object) {
    g_selKind = object.kind;
    g_selName = object.root->GetName();
    g_selOrdinal = object.ordinal;
    g_hasSelection = true;
}

const WDBParameterObject* FindSelected(const std::vector<WDBParameterObject>& objects) {
    if (!g_hasSelection) return nullptr;
    for (const WDBParameterObject& object : objects) {
        if (IsSelected(object)) return &object;
    }
    return nullptr;
}

bool ContainsNoCase(const char* text, const char* needle) {
    if (!needle || !needle[0]) return true;
    if (!text) return false;
    const size_t n = std::strlen(needle);
    for (const char* p = text; *p; ++p) {
        size_t i = 0;
        while (i < n && p[i]
               && std::tolower(static_cast<unsigned char>(p[i])) == std::tolower(static_cast<unsigned char>(needle[i]))) {
            ++i;
        }
        if (i == n) return true;
    }
    return false;
}

s32 Snap(s32 value) {
    if (!g_snap || g_snapSize <= 1) return value;
    const f32 grid = static_cast<f32>(g_snapSize);
    return static_cast<s32>(std::round(static_cast<f32>(value) / grid) * grid);
}

// ---------------------------------------------------------------- projection

Camera* GameCamera() {
    return g_display ? g_display->GetCamera() : nullptr;
}

// World point -> ImGui screen position, with the same projection and view
// matrices the renderer uses for the 3D scene (so boxes sit on the models).
bool Project(const LVector& point, ImVec2& out) {
    Camera* camera = GameCamera();
    if (!camera) return false;
    tMatrixCamera* p3dCamera = camera->GetP3DCamera();
    if (!p3dCamera || !p3dCamera->HasProjectionMatrix()) return false;
    const Mat4& v = p3dCamera->GetWorldToCameraMatrix();
    Mat4 p = p3dCamera->GetProjectionMatrix();
    if (p3d::context && p3d::context->GetWorldMirror()) p.m[0] = -p.m[0];
    const Mat4 m = p * v;
    const f32 x = static_cast<f32>(point.x), y = static_cast<f32>(point.y), z = static_cast<f32>(point.z);
    const f32 cx = m.m[0] * x + m.m[4] * y + m.m[8] * z + m.m[12];
    const f32 cy = m.m[1] * x + m.m[5] * y + m.m[9] * z + m.m[13];
    const f32 cw = m.m[3] * x + m.m[7] * y + m.m[11] * z + m.m[15];
    if (cw <= 1.0f) return false; // behind or too close to the camera
    const f32 nx = cx / cw, ny = cy / cw;
    if (nx < -4.0f || nx > 4.0f || ny < -4.0f || ny > 4.0f) return false;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    out = ImVec2(viewport->Pos.x + (nx * 0.5f + 0.5f) * viewport->Size.x,
                 viewport->Pos.y + (0.5f - ny * 0.5f) * viewport->Size.y);
    return true;
}

LVector Offset(const LVector& p, f32 dx, f32 dy, f32 dz) {
    return { p.x + static_cast<s32>(dx), p.y + static_cast<s32>(dy), p.z + static_cast<s32>(dz) };
}

f32 Length(const ImVec2& v) {
    return std::sqrt(v.x * v.x + v.y * v.y);
}

f32 DistanceToSegment(const ImVec2& p, const ImVec2& a, const ImVec2& b) {
    const ImVec2 ab(b.x - a.x, b.y - a.y);
    const f32 len2 = ab.x * ab.x + ab.y * ab.y;
    f32 t = len2 > 0.0f ? ((p.x - a.x) * ab.x + (p.y - a.y) * ab.y) / len2 : 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    const ImVec2 q(a.x + ab.x * t - p.x, a.y + ab.y * t - p.y);
    return Length(q);
}

// ---------------------------------------------------------------- camera input

void UpdateCameraInput() {
    ImGuiIO& io = ImGui::GetIO();
    LE::EditorCamera& cam = LE::GetEditorCamera();
    if (!cam.valid || LE::IsPlayMode()) {
        if (g_drag == DragMode::Look) g_drag = DragMode::None;
        return;
    }

    // Like other editors: hold the right mouse button over the level to look
    // around and fly with W A S D / Q E.
    if (g_drag == DragMode::None && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !io.WantCaptureMouse) {
        g_drag = DragMode::Look;
    }
    const bool looking = g_drag == DragMode::Look;
    if (looking && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) g_drag = DragMode::None;

    f32 fx, fy, fz;
    LE::GetCameraForward(fx, fy, fz);
    f32 rx = std::cos(cam.yaw), rz = -std::sin(cam.yaw);
    const LVector eye = { static_cast<s32>(cam.x), static_cast<s32>(cam.y), static_cast<s32>(cam.z) };
    const LVector ahead = Offset(eye, fx * 1000.0f, fy * 1000.0f, fz * 1000.0f);
    ImVec2 a, b;
    if (Project(ahead, a) && Project(Offset(ahead, rx * 100.0f, 0.0f, rz * 100.0f), b) && b.x < a.x) {
        rx = -rx;
        rz = -rz;
    }
    if (Project(ahead, a) && Project(Offset(ahead, 0.0f, cam.upSign * 100.0f, 0.0f), b) && b.y > a.y) {
        cam.upSign = -cam.upSign;
    }

    if (looking) {
        cam.yaw += io.MouseDelta.x * 0.005f;
        cam.pitch -= io.MouseDelta.y * 0.005f;
        cam.pitch = std::clamp(cam.pitch, -1.45f, 1.45f);
        if (io.MouseWheel != 0.0f) {
            cam.speed = std::clamp(cam.speed * (io.MouseWheel > 0.0f ? 1.25f : 0.8f), 100.0f, 20000.0f);
        }
        const f32 step = cam.speed * io.DeltaTime * (io.KeyShift ? 3.0f : 1.0f);
        f32 mx = 0.0f, my = 0.0f, mz = 0.0f;
        if (ImGui::IsKeyDown(ImGuiKey_W)) { mx += fx; my += fy; mz += fz; }
        if (ImGui::IsKeyDown(ImGuiKey_S)) { mx -= fx; my -= fy; mz -= fz; }
        if (ImGui::IsKeyDown(ImGuiKey_D)) { mx += rx; mz += rz; }
        if (ImGui::IsKeyDown(ImGuiKey_A)) { mx -= rx; mz -= rz; }
        if (ImGui::IsKeyDown(ImGuiKey_E)) { my += cam.upSign; }
        if (ImGui::IsKeyDown(ImGuiKey_Q)) { my -= cam.upSign; }
        cam.x += mx * step;
        cam.y += my * step;
        cam.z += mz * step;
        return;
    }

    if (io.WantCaptureMouse) return;
    // Wheel: move forward / back.
    if (io.MouseWheel != 0.0f) {
        const f32 step = cam.speed * 0.35f * io.MouseWheel;
        cam.x += fx * step;
        cam.y += fy * step;
        cam.z += fz * step;
    }
    // Middle mouse drag: pan.
    if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
        const f32 k = cam.speed * 0.0025f;
        cam.x -= rx * io.MouseDelta.x * k;
        cam.z -= rz * io.MouseDelta.x * k;
        cam.y += cam.upSign * io.MouseDelta.y * k;
    }
}

// ---------------------------------------------------------------- viewport overlay

void DrawLabel(ImDrawList* draw, const ImVec2& at, const std::string& text) {
    draw->AddText(ImVec2(at.x + 1, at.y + 1), IM_COL32(0, 0, 0, 255), text.c_str());
    draw->AddText(at, IM_COL32(255, 255, 255, 255), text.c_str());
}

// Fixed-size gizmo: arrow directions on screen and pixels per world unit.
struct GizmoAxis {
    bool valid = false;
    ImVec2 end;
    ImVec2 perUnit; // screen pixels moved per world unit along this axis
};

bool BuildGizmo(const LVector& anchor, ImVec2& center, GizmoAxis axes[3]) {
    if (!Project(anchor, center)) return false;
    constexpr f32 probe = 32.0f;
    constexpr f32 arrowPixels = 90.0f;
    const f32 up = LE::GetEditorCamera().upSign;
    const LVector tips[3] = { Offset(anchor, probe, 0.0f, 0.0f), Offset(anchor, 0.0f, up * probe, 0.0f), Offset(anchor, 0.0f, 0.0f, probe) };
    for (int i = 0; i < 3; ++i) {
        axes[i] = GizmoAxis{};
        ImVec2 tip;
        if (!Project(tips[i], tip)) continue;
        const ImVec2 d(tip.x - center.x, tip.y - center.y);
        const f32 len = Length(d);
        if (len < 0.5f || len > 4000.0f) continue;
        axes[i].valid = true;
        axes[i].perUnit = ImVec2(d.x / probe, d.y / probe);
        axes[i].end = ImVec2(center.x + d.x / len * arrowPixels, center.y + d.y / len * arrowPixels);
    }
    return true;
}

void DrawCorners(ImDrawList* draw, const ImVec2 screen[8], const bool visible[8], ImU32 color, f32 thickness) {
    for (int i = 0; i < 8; ++i) {
        for (int bit = 1; bit <= 4; bit <<= 1) {
            if (i & bit) continue;
            const int j = i | bit;
            if (visible[i] && visible[j]) draw->AddLine(screen[i], screen[j], color, thickness);
        }
    }
}

f32 Cross(const ImVec2& o, const ImVec2& a, const ImVec2& b) {
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

// Outline (convex hull) of the 8 projected corners, counter-clockwise.
std::vector<ImVec2> ComputeHull(const ImVec2 pts[8]) {
    std::vector<ImVec2> v(pts, pts + 8);
    std::sort(v.begin(), v.end(), [](const ImVec2& a, const ImVec2& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    std::vector<ImVec2> hull(16);
    int k = 0;
    for (int i = 0; i < 8; ++i) {
        while (k >= 2 && Cross(hull[k - 2], hull[k - 1], v[i]) <= 0) --k;
        hull[k++] = v[i];
    }
    for (int i = 6, t = k + 1; i >= 0; --i) {
        while (k >= t && Cross(hull[k - 2], hull[k - 1], v[i]) <= 0) --k;
        hull[k++] = v[i];
    }
    hull.resize(k > 0 ? k - 1 : 0);
    return hull;
}

// Is p inside the outline (convex hull) of the 8 projected corners?
bool InsideHull(const ImVec2 pts[8], const ImVec2& p) {
    std::vector<ImVec2> v(pts, pts + 8);
    std::sort(v.begin(), v.end(), [](const ImVec2& a, const ImVec2& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    std::vector<ImVec2> hull(16);
    int k = 0;
    for (int i = 0; i < 8; ++i) {
        while (k >= 2 && Cross(hull[k - 2], hull[k - 1], v[i]) <= 0) --k;
        hull[k++] = v[i];
    }
    for (int i = 6, t = k + 1; i >= 0; --i) {
        while (k >= t && Cross(hull[k - 2], hull[k - 1], v[i]) <= 0) --k;
        hull[k++] = v[i];
    }
    if (k < 4) return false;
    for (int i = 0; i < k - 1; ++i) {
        if (Cross(hull[i], hull[i + 1], p) < 0) return false;
    }
    return true;
}

// ---------------------------------------------------------------- scenario

const char* ObjectName(const std::vector<WDBParameterObject>& objects, int index) {
    if (index < 0 || index >= static_cast<int>(objects.size()) || !objects[index].root) return "?";
    const char* name = objects[index].root->GetName();
    if (name && name[0]) return name;
    // Unnamed object: its kind and number in the level.
    static std::string names[8];
    static int next = 0;
    std::string& text = names[next++ & 7];
    text = LE::DescribeObject(objects[index]) + " #" + std::to_string(objects[index].ordinal + 1);
    return text.c_str();
}

std::string CharacterTypeName(u32 type) {
    if (type >= 1 && type <= 28) return g_charNameTable[type];
    return std::to_string(type);
}

ImU32 LinkColor(LE::LinkKind kind) {
    switch (kind) {
        case LE::LinkKind::Zone: return IM_COL32(255, 160, 40, 255);
        case LE::LinkKind::DoorUnlock: return IM_COL32(60, 230, 90, 255);
        case LE::LinkKind::DoorTarget: return IM_COL32(60, 220, 230, 255);
        case LE::LinkKind::TriggerTarget: return IM_COL32(255, 235, 60, 255);
        case LE::LinkKind::GeneratorZone: return IM_COL32(190, 110, 255, 255);
        case LE::LinkKind::GeneratorSpawn: return IM_COL32(255, 90, 200, 255);
        case LE::LinkKind::Teleport: return IM_COL32(90, 150, 255, 255);
        case LE::LinkKind::SubZone: return IM_COL32(170, 170, 170, 255);
        default: return IM_COL32(235, 235, 235, 255);
    }
}

std::string LinkShort(LE::LinkKind kind) {
    switch (kind) {
        case LE::LinkKind::Zone: return Text("boundaries", "3E_LE_L_ZONE");
        case LE::LinkKind::DoorUnlock: return Text("opens door when cleared", "3E_LE_L_DOOROPEN");
        case LE::LinkKind::DoorTarget: return Text("leads to", "3E_LE_L_DOORTO");
        case LE::LinkKind::TriggerTarget: return Text("switches", "3E_LE_L_TRIGGER");
        case LE::LinkKind::GeneratorZone: return Text("sends enemies", "3E_LE_L_GENZONE");
        case LE::LinkKind::GeneratorSpawn: return Text("enemies come from", "3E_LE_L_GENSPAWN");
        case LE::LinkKind::Teleport: return Text("takes Jackie to", "3E_LE_L_TELEPORT");
        case LE::LinkKind::SubZone: return Text("part of", "3E_LE_L_SUBZONE");
        default: return Text("refers to", "3E_LE_L_OTHER");
    }
}

std::string LinkSentence(const LE::ScenarioLink& link, const std::vector<WDBParameterObject>& objects) {
    const char* a = ObjectName(objects, link.from);
    const char* b = ObjectName(objects, link.to);
    switch (link.kind) {
        case LE::LinkKind::Zone:
            return link.implicit ? Format("%s stands inside zone %s: these are its boundaries.", "3E_LE_S_ZONEPOS", a, b)
                                 : Format("%s fights only inside zone %s: these are its boundaries.", "3E_LE_S_ZONE", a, b);
        case LE::LinkKind::DoorUnlock:
            return Format("Door %s opens when every enemy in zone %s is beaten.", "3E_LE_S_DOOROPEN", a, b);
        case LE::LinkKind::DoorTarget: return Format("Door %s leads to %s.", "3E_LE_S_DOORTO", a, b);
        case LE::LinkKind::TriggerTarget: return Format("Trigger %s switches %s.", "3E_LE_S_TRIGGER", a, b);
        case LE::LinkKind::GeneratorZone: {
            const u32 type = LE::GetGeneratedType(objects[link.from]);
            return Format("Generator %s sends %s enemies into zone %s.", "3E_LE_S_GENZONE", a, CharacterTypeName(type).c_str(), b);
        }
        case LE::LinkKind::GeneratorSpawn: return Format("Generator %s brings its enemies in at %s.", "3E_LE_S_GENSPAWN", a, b);
        case LE::LinkKind::Teleport: return Format("%s takes Jackie to %s.", "3E_LE_S_TELEPORT", a, b);
        case LE::LinkKind::SubZone: return Format("%s is a part of zone %s.", "3E_LE_S_SUBZONE", a, b);
        default: return Format("%s refers to %s (attribute %d).", "3E_LE_S_OTHER", a, b, static_cast<int>(link.attribId));
    }
}

int SelectedIndex(const std::vector<WDBParameterObject>& objects) {
    if (!g_hasSelection) return -1;
    for (int i = 0; i < static_cast<int>(objects.size()); ++i) {
        if (IsSelected(objects[i])) return i;
    }
    return -1;
}

// Zones that bound the selected object: a character's zone, a door's or a
// generator's zone, or the selected zone itself.
std::vector<int> BoundaryZones(int selected, const std::vector<WDBParameterObject>& objects) {
    std::vector<int> zones;
    if (selected < 0) return zones;
    if (LE::GetCategory(objects[selected]) == LE::Category::Zone) zones.push_back(selected);
    for (const LE::ScenarioLink& link : g_links) {
        if (link.from != selected) continue;
        if (link.kind == LE::LinkKind::Zone || link.kind == LE::LinkKind::DoorUnlock || link.kind == LE::LinkKind::GeneratorZone
            || link.kind == LE::LinkKind::SubZone) {
            zones.push_back(link.to);
        }
    }
    return zones;
}

LVector Forward(s32 yaw, f32 length) {
    const f32 a = static_cast<f32>(yaw & 0xFFFF) * (6.2831853f / 65536.0f);
    return { static_cast<s32>(std::sin(a) * length), 0, static_cast<s32>(std::cos(a) * length) };
}

// Character that is not in the level yet (it appears later, from a generator
// or when Jackie gets near): drawn as a figure where it will stand.
void DrawGhost(ImDrawList* draw, const LVector& feet, s32 yaw, ImU32 color, bool strong) {
    const f32 up = LE::GetEditorCamera().upSign;
    const f32 h = 720.0f;
    const f32 a = static_cast<f32>(yaw & 0xFFFF) * (6.2831853f / 65536.0f);
    const f32 fx = std::sin(a), fz = std::cos(a);
    const f32 rx = std::cos(a), rz = -std::sin(a);
    auto at = [&](f32 side, f32 height, f32 ahead) {
        return Offset(feet, rx * side + fx * ahead, up * height, rz * side + fz * ahead);
    };
    const LVector pts[] = {
        at(-70, 0, 0), at(70, 0, 0),         // 0 1 feet
        at(0, h * 0.5f, 0),                  // 2 hip
        at(0, h * 0.82f, 0),                 // 3 neck
        at(-130, h * 0.8f, 0), at(130, h * 0.8f, 0), // 4 5 shoulders
        at(-160, h * 0.5f, 40), at(160, h * 0.5f, 40), // 6 7 hands
        at(0, h * 0.93f, 0),                 // 8 head
        at(0, h * 0.93f, 110),               // 9 nose (facing)
    };
    ImVec2 sp[10];
    for (int i = 0; i < 10; ++i) {
        if (!Project(pts[i], sp[i])) return;
    }
    const ImU32 col = strong ? color : ((color & 0x00FFFFFFu) | 0xB4000000u);
    const f32 w = strong ? 3.0f : 2.0f;
    draw->AddLine(sp[0], sp[2], col, w);
    draw->AddLine(sp[1], sp[2], col, w);
    draw->AddLine(sp[2], sp[3], col, w);
    draw->AddLine(sp[4], sp[5], col, w);
    draw->AddLine(sp[4], sp[6], col, w);
    draw->AddLine(sp[5], sp[7], col, w);
    const f32 headRadius = std::max(3.0f, Length(ImVec2(sp[8].x - sp[3].x, sp[8].y - sp[3].y)) * 0.9f);
    draw->AddCircle(sp[8], headRadius, col, 16, w);
    draw->AddLine(sp[8], sp[9], col, w);
}

void DrawArrow(ImDrawList* draw, const ImVec2& a, const ImVec2& b, ImU32 color, f32 thickness) {
    draw->AddLine(a, b, color, thickness);
    const ImVec2 d(b.x - a.x, b.y - a.y);
    const f32 len = Length(d);
    if (len < 12.0f) return;
    const ImVec2 u(d.x / len, d.y / len);
    const f32 s = 6.0f + thickness * 2.0f;
    draw->AddTriangleFilled(b, ImVec2(b.x - u.x * s - u.y * s * 0.6f, b.y - u.y * s + u.x * s * 0.6f),
                            ImVec2(b.x - u.x * s + u.y * s * 0.6f, b.y - u.y * s - u.x * s * 0.6f), color);
}

void DrawLinks(ImDrawList* draw, const std::vector<WDBParameterObject>& objects, int selected) {
    if (!g_showLinks && !g_showAllLinks) return;
    for (const LE::ScenarioLink& link : g_links) {
        const bool mine = selected >= 0 && (link.from == selected || link.to == selected);
        if (!(mine && g_showLinks) && !g_showAllLinks) continue;
        // Arrow follows the story: a cleared zone opens the door.
        int from = link.from, to = link.to;
        if (link.kind == LE::LinkKind::DoorUnlock) std::swap(from, to);
        ImVec2 a, b;
        if (!Project(LE::GetObjectCentre(objects[from]), a) || !Project(LE::GetObjectCentre(objects[to]), b)) continue;
        ImU32 color = LinkColor(link.kind);
        if (!mine) color = (color & 0x00FFFFFFu) | 0x70000000u;
        DrawArrow(draw, a, b, color, mine ? 2.5f : 1.2f);
        if (mine) {
            const ImVec2 mid((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
            const std::string text = LinkShort(link.kind);
            const ImVec2 size = ImGui::CalcTextSize(text.c_str());
            draw->AddRectFilled(ImVec2(mid.x - 3, mid.y - 2), ImVec2(mid.x + size.x + 3, mid.y + size.y + 2), IM_COL32(0, 0, 0, 170), 3.0f);
            draw->AddText(mid, color, text.c_str());
        }
    }
}

// ---------------------------------------------------------------- level map

void DrawWorldBox(ImDrawList* draw, const LVector& lo, const LVector& hi, ImU32 color, f32 thickness) {
    ImVec2 screen[8];
    bool visible[8];
    for (int c = 0; c < 8; ++c) {
        const LVector p = { (c & 1) ? hi.x : lo.x, (c & 2) ? hi.y : lo.y, (c & 4) ? hi.z : lo.z };
        visible[c] = Project(p, screen[c]);
    }
    DrawCorners(draw, screen, visible, color, thickness);
}

void UpdateScenes(const std::vector<WDBParameterObject>& objects) {
    static int frames = 0;
    static size_t lastCount = 0;
    static s32 lastLevel = -1;
    static u32 lastPetal = 0;
    const bool partChanged = LE::CapturedLevelID() != lastLevel || LE::CapturedPetalIndex() != lastPetal;
    if (partChanged) {
        g_activeScene = -1;
        g_isolateScene = false;
    }
    if (!partChanged && objects.size() == lastCount && ++frames < 20 && !g_scenes.empty()) return;
    frames = 0;
    lastCount = objects.size();
    lastLevel = LE::CapturedLevelID();
    lastPetal = LE::CapturedPetalIndex();
    g_scenes = LE::BuildScenes(objects, g_links);
    g_objectScene.assign(objects.size(), -1);
    for (int s = 0; s < static_cast<int>(g_scenes.size()); ++s) {
        for (int index : g_scenes[s].objects) g_objectScene[index] = s;
    }
    if (g_activeScene >= static_cast<int>(g_scenes.size())) g_activeScene = -1;
}

void ApplySceneFilter() {
    if (g_isolateScene && g_activeScene >= 0 && g_activeScene < static_cast<int>(g_scenes.size())) {
        LE::SetShownBlocks(g_scenes[g_activeScene].blocks);
    }
    else LE::SetShownBlocks({});
}

int g_openSceneRequest = -1; // open this scene's entry in the map list

void FocusScene(int scene) {
    if (scene < 0 || scene >= static_cast<int>(g_scenes.size())) return;
    g_activeScene = scene;
    g_openSceneRequest = scene;
    LE::FocusCameraOnBox(g_scenes[scene].min, g_scenes[scene].max);
}

void DrawSceneOverlay(ImDrawList* draw, const std::vector<WDBParameterObject>& objects) {
    for (int s = 0; s < static_cast<int>(g_scenes.size()); ++s) {
        const bool active = s == g_activeScene;
        if (!active && s != g_hoverScene) continue;
        const LE::LevelScene& scene = g_scenes[s];
        const ImU32 color = active ? IM_COL32(80, 220, 255, 230) : IM_COL32(80, 220, 255, 120);
        DrawWorldBox(draw, scene.min, scene.max, color, active ? 2.5f : 1.5f);
        ImVec2 at;
        const LVector top = { (scene.min.x + scene.max.x) / 2, LE::GetEditorCamera().upSign < 0 ? scene.min.y : scene.max.y,
                              (scene.min.z + scene.max.z) / 2 };
        if (Project(top, at)) DrawLabel(draw, at, Format("Scene %d", "3E_LE_SCENELABEL", s + 1));
        // Exits: teleporter -> where it drops Jackie.
        for (const LE::SceneExit& exit : scene.exits) {
            ImVec2 a, b;
            if (!Project(LE::GetObjectCentre(objects[exit.teleporter]), a) || !Project(objects[exit.target].root->pos, b)) continue;
            DrawArrow(draw, a, b, IM_COL32(90, 255, 120, 230), 2.5f);
            DrawLabel(draw, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f),
                      Format("-> scene %d", "3E_LE_TOSCENE", exit.toScene + 1));
        }
    }
}

void DrawViewport(const std::vector<WDBParameterObject>& objects) {
    ImDrawList* draw = ImGui::GetBackgroundDrawList(ImGui::GetMainViewport());
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const LE::EditorCamera& cam = LE::GetEditorCamera();

    struct Shape {
        int index;
        bool model;
        bool zone;
        bool ghost;
        LVector corners[8];
        LVector anchor;
        ImVec2 screen[8];
        bool visible[8];
        bool allVisible;
        ImVec2 icon;
        bool iconOnScreen;
        f32 depth;
    };
    std::vector<Shape> shapes;
    shapes.reserve(objects.size());

    // Hovered object: an icon under the mouse wins, else the nearest model whose
    // outline contains the mouse.
    int hovered = -1;
    f32 bestIcon = 10.0f;
    f32 bestDepth = 1e30f;
    bool hoveredByIcon = false;

    for (int i = 0; i < static_cast<int>(objects.size()); ++i) {
        const WDBParameterObject& object = objects[i];
        const LE::Category category = LE::GetCategory(object);
        const bool selected = IsSelected(object);
        if (!selected && !g_categoryVisible[CategoryIndex(category)]) continue;
        if (LE::IsDeleted(object) && LE::IsAdded(object) && !selected) continue;
        if (!selected && g_isolateScene && g_activeScene >= 0
            && (i >= static_cast<int>(g_objectScene.size()) || g_objectScene[i] != g_activeScene)) continue;

        Shape shape{};
        shape.index = i;
        shape.zone = std::strcmp(object.kind, "volume") == 0;
        shape.model = LE::GetObjectCorners(object, shape.corners, shape.anchor);
        if (g_showGhosts && LE::IsCharacter(object) && !LE::IsDeleted(object) && !LE::HasVisibleModel(object)) {
            // Not in the level yet: pick it by the figure drawn where it will stand.
            const f32 up = LE::GetEditorCamera().upSign;
            const LVector& p = object.root->pos;
            for (int c = 0; c < 8; ++c) {
                shape.corners[c] = Offset(p, (c & 1) ? 175.0f : -175.0f, (c & 2) ? up * 720.0f : 0.0f, (c & 4) ? 175.0f : -175.0f);
            }
            shape.anchor = p;
            shape.model = true;
            shape.ghost = true;
        }
        shape.allVisible = true;
        f32 cx = 0.0f, cy = 0.0f, cz = 0.0f;
        for (int c = 0; c < 8; ++c) {
            shape.visible[c] = Project(shape.corners[c], shape.screen[c]);
            shape.allVisible = shape.allVisible && shape.visible[c];
            cx += shape.corners[c].x * 0.125f;
            cy += shape.corners[c].y * 0.125f;
            cz += shape.corners[c].z * 0.125f;
        }
        shape.depth = (cx - cam.x) * (cx - cam.x) + (cy - cam.y) * (cy - cam.y) + (cz - cam.z) * (cz - cam.z);
        shape.iconOnScreen = Project(shape.model ? shape.anchor : object.root->pos, shape.icon);
        shapes.push_back(shape);

        if (shape.model && !shape.zone && shape.allVisible && !hoveredByIcon && shape.depth < bestDepth
            && InsideHull(shape.screen, mouse)) {
            bestDepth = shape.depth;
            hovered = i;
        }
        const bool showIcon = !shape.model || g_showIcons;
        if (showIcon && shape.iconOnScreen) {
            const f32 d = Length(ImVec2(shape.icon.x - mouse.x, shape.icon.y - mouse.y));
            if (d < bestIcon) {
                bestIcon = d;
                hovered = i;
                hoveredByIcon = true;
            }
        }
    }
    if (io.WantCaptureMouse || g_drag != DragMode::None) hovered = -1;

    const WDBParameterObject* selected = FindSelected(objects);
    LVector selectedAnchor = selected ? selected->root->pos : LVector{};

    for (const Shape& shape : shapes) {
        const WDBParameterObject& object = objects[shape.index];
        const LE::Category category = LE::GetCategory(object);
        const bool isSelected = IsSelected(object);
        const bool isHovered = shape.index == hovered;
        const ImU32 color = CategoryColor(category);
        if (isSelected) selectedAnchor = shape.model ? shape.anchor : object.root->pos;

        if (shape.zone) {
            if (g_showZones || isSelected || isHovered) {
                const ImU32 zoneColor = isSelected ? IM_COL32(255, 255, 255, 230) : (isHovered ? color : (color & 0x50FFFFFFu));
                DrawCorners(draw, shape.screen, shape.visible, zoneColor, isSelected ? 2.0f : 1.0f);
            }
        }
        else if (shape.model && (isSelected || isHovered || LE::IsAdded(object) || LE::IsDeleted(object))) {
            ImU32 boxColor = isSelected ? IM_COL32(255, 255, 255, 255) : color;
            if (!isSelected && !isHovered) boxColor = LE::IsDeleted(object) ? IM_COL32(255, 40, 40, 200) : IM_COL32(60, 255, 60, 200);
            DrawCorners(draw, shape.screen, shape.visible, boxColor, isSelected ? 2.5f : 1.5f);
        }

        const bool showIcon = !shape.model || g_showIcons || shape.zone;
        if (showIcon && shape.iconOnScreen) {
            const f32 radius = isSelected ? 8.0f : (isHovered ? 7.0f : 5.0f);
            if (LE::IsDeleted(object)) {
                draw->AddLine(ImVec2(shape.icon.x - 6, shape.icon.y - 6), ImVec2(shape.icon.x + 6, shape.icon.y + 6), IM_COL32(255, 40, 40, 255), 2.5f);
                draw->AddLine(ImVec2(shape.icon.x - 6, shape.icon.y + 6), ImVec2(shape.icon.x + 6, shape.icon.y - 6), IM_COL32(255, 40, 40, 255), 2.5f);
            }
            else {
                draw->AddCircleFilled(shape.icon, radius, color);
                draw->AddCircle(shape.icon, radius + 1.0f, IM_COL32(0, 0, 0, 200), 0, 1.5f);
                if (LE::IsAdded(object)) draw->AddCircle(shape.icon, radius + 4.0f, IM_COL32(60, 255, 60, 255), 0, 2.0f);
                else if (LE::IsChanged(object)) draw->AddCircle(shape.icon, radius + 4.0f, IM_COL32(255, 210, 40, 255), 0, 1.5f);
            }
        }

        if (g_showLabels || isSelected || isHovered) {
            const std::string label = std::string(object.root->GetName()) + "  (" + LE::DescribeObject(object) + ")";
            ImVec2 at(shape.icon.x + 10.0f, shape.icon.y - 8.0f);
            if (shape.model && shape.allVisible && !shape.zone) {
                f32 top = 1e9f, left = 1e9f;
                for (int c = 0; c < 8; ++c) { top = std::min(top, shape.screen[c].y); left = std::min(left, shape.screen[c].x); }
                at = ImVec2(left, top - 18.0f);
            }
            DrawLabel(draw, at, label);
        }
    }

    // Story of the level: boundaries of the selected object, its links, and
    // characters that are not in the level yet.
    const int selectedIndex = SelectedIndex(objects);
    {
        std::vector<int> shapeOf(objects.size(), -1);
        for (int s = 0; s < static_cast<int>(shapes.size()); ++s) shapeOf[shapes[s].index] = s;
        for (int zone : BoundaryZones(selectedIndex, objects)) {
            int si = zone >= 0 && zone < static_cast<int>(shapeOf.size()) ? shapeOf[zone] : -1;
            Shape tmp{};
            if (si < 0) {
                // Zone hidden by the filters: still show the boundaries.
                tmp.index = zone;
                LE::GetObjectCorners(objects[zone], tmp.corners, tmp.anchor);
                tmp.allVisible = true;
                for (int c = 0; c < 8; ++c) {
                    tmp.visible[c] = Project(tmp.corners[c], tmp.screen[c]);
                    tmp.allVisible = tmp.allVisible && tmp.visible[c];
                }
            }
            const Shape& z = si >= 0 ? shapes[si] : tmp;
            const ImU32 fill = zone == selectedIndex ? IM_COL32(255, 255, 255, 28) : IM_COL32(255, 160, 40, 40);
            const ImU32 edge = zone == selectedIndex ? IM_COL32(255, 255, 255, 230) : IM_COL32(255, 160, 40, 255);
            if (z.allVisible) {
                const std::vector<ImVec2> hull = ComputeHull(z.screen);
                if (hull.size() >= 3) draw->AddConvexPolyFilled(hull.data(), static_cast<int>(hull.size()), fill);
            }
            else {
                // Zone partly behind the camera: shade the faces that are in view.
                static const int faces[6][4] = { { 0, 2, 6, 4 }, { 1, 3, 7, 5 }, { 0, 1, 5, 4 },
                                                 { 2, 3, 7, 6 }, { 0, 1, 3, 2 }, { 4, 5, 7, 6 } };
                for (const auto& f : faces) {
                    if (z.visible[f[0]] && z.visible[f[1]] && z.visible[f[2]] && z.visible[f[3]]) {
                        draw->AddQuadFilled(z.screen[f[0]], z.screen[f[1]], z.screen[f[2]], z.screen[f[3]], fill);
                    }
                }
            }
            DrawCorners(draw, z.screen, z.visible, edge, 2.5f);
            if (zone != selectedIndex && z.visible[2]) {
                DrawLabel(draw, ImVec2(z.screen[2].x, z.screen[2].y - 18.0f),
                          Format("Boundaries of %s (zone %s)", "3E_LE_BOUNDS", ObjectName(objects, selectedIndex), ObjectName(objects, zone)));
            }
        }
        DrawLinks(draw, objects, selectedIndex);
        DrawSceneOverlay(draw, objects);
        for (const Shape& shape : shapes) {
            if (!shape.ghost) continue;
            const WDBParameterObject& object = objects[shape.index];
            const bool strong = IsSelected(object) || shape.index == hovered;
            DrawGhost(draw, object.root->pos, LE::GetYaw(object), CategoryColor(LE::GetCategory(object)), strong);
        }
    }

    // Gizmo on the selected object (fixed size on screen): move, rotate or resize.
    static const ImU32 axisColors[3] = { IM_COL32(255, 60, 60, 255), IM_COL32(60, 255, 60, 255), IM_COL32(60, 120, 255, 255) };
    const bool editable = selected && !LE::IsDeleted(*selected) && !LE::IsPlayMode();
    const bool canRotate = editable && (std::strcmp(selected->kind, "point") == 0 || std::strcmp(selected->kind, "mesh") == 0)
        && selected->root->type == 6 && selected->root->subType != 0;
    const bool canScale = editable && LE::CanResize(*selected);
    LVector gizmoAnchor = selectedAnchor;
    if (g_tool == Tool::Scale && canScale) gizmoAnchor = LE::GetObjectCentre(*selected);
    ImVec2 center;
    GizmoAxis axes[3];
    const bool gizmo = editable && BuildGizmo(gizmoAnchor, center, axes);
    int hoveredAxis = -1; // 0-2 axis, 3 centre square, 4 rotate ring
    constexpr f32 ringRadius = 75.0f;
    if (gizmo && g_tool == Tool::Move) {
        for (int a = 0; a < 3; ++a) {
            if (axes[a].valid && DistanceToSegment(mouse, center, axes[a].end) < 8.0f) hoveredAxis = a;
        }
        if (std::fabs(mouse.x - center.x) < 9.0f && std::fabs(mouse.y - center.y) < 9.0f) hoveredAxis = 3;
        if (io.WantCaptureMouse) hoveredAxis = -1;
        for (int a = 0; a < 3; ++a) {
            if (!axes[a].valid) continue;
            const bool active = (g_drag == static_cast<DragMode>(static_cast<int>(DragMode::AxisX) + a)) || hoveredAxis == a;
            const ImU32 col = active ? IM_COL32(255, 255, 255, 255) : axisColors[a];
            draw->AddLine(center, axes[a].end, col, 3.5f);
            draw->AddCircleFilled(axes[a].end, 6.0f, col);
        }
        const bool planeActive = g_drag == DragMode::PlaneXZ || hoveredAxis == 3;
        draw->AddRectFilled(ImVec2(center.x - 7, center.y - 7), ImVec2(center.x + 7, center.y + 7),
                            planeActive ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 220, 60, 255));
    }
    else if (gizmo && g_tool == Tool::Rotate) {
        if (canRotate) {
            const f32 dist = Length(ImVec2(mouse.x - center.x, mouse.y - center.y));
            if (std::fabs(dist - ringRadius) < 10.0f && !io.WantCaptureMouse) hoveredAxis = 4;
            const bool active = g_drag == DragMode::Rotate || hoveredAxis == 4;
            draw->AddCircle(center, ringRadius, active ? IM_COL32(255, 255, 255, 255) : IM_COL32(60, 120, 255, 255), 64, 3.5f);
            ImVec2 facing;
            const s32 yaw = LE::GetYaw(*selected);
            if (Project(Offset(gizmoAnchor, Forward(yaw, 400.0f).x, 0.0f, Forward(yaw, 400.0f).z), facing)) {
                const ImVec2 d(facing.x - center.x, facing.y - center.y);
                const f32 len = Length(d);
                if (len > 0.5f) DrawArrow(draw, center, ImVec2(center.x + d.x / len * ringRadius, center.y + d.y / len * ringRadius),
                                          IM_COL32(255, 220, 60, 255), 3.0f);
            }
            char degrees[32];
            std::snprintf(degrees, sizeof(degrees), "%d deg", static_cast<int>(std::lround(yaw * 360.0 / 65536.0)) % 360);
            DrawLabel(draw, ImVec2(center.x + ringRadius + 6.0f, center.y - 8.0f), degrees);
        }
        else {
            DrawLabel(draw, ImVec2(center.x + 12.0f, center.y - 8.0f), Text("This kind of object cannot turn.", "3E_LE_NOROTATE"));
        }
    }
    else if (gizmo && g_tool == Tool::Scale) {
        if (canScale) {
            const bool sphere = std::strcmp(selected->kind, "sphere") == 0;
            for (int a = 0; a < 3 && !sphere; ++a) {
                if (axes[a].valid && DistanceToSegment(mouse, center, axes[a].end) < 8.0f) hoveredAxis = a;
            }
            if (std::fabs(mouse.x - center.x) < 10.0f && std::fabs(mouse.y - center.y) < 10.0f) hoveredAxis = 3;
            if (io.WantCaptureMouse) hoveredAxis = -1;
            for (int a = 0; a < 3 && !sphere; ++a) {
                if (!axes[a].valid) continue;
                const bool active = (g_drag == static_cast<DragMode>(static_cast<int>(DragMode::ScaleX) + a)) || hoveredAxis == a;
                const ImU32 col = active ? IM_COL32(255, 255, 255, 255) : axisColors[a];
                draw->AddLine(center, axes[a].end, col, 3.5f);
                draw->AddRectFilled(ImVec2(axes[a].end.x - 6, axes[a].end.y - 6), ImVec2(axes[a].end.x + 6, axes[a].end.y + 6), col);
            }
            const bool allActive = g_drag == DragMode::ScaleAll || hoveredAxis == 3;
            draw->AddRectFilled(ImVec2(center.x - 9, center.y - 9), ImVec2(center.x + 9, center.y + 9),
                                allActive ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 220, 60, 255));
            LVector half;
            if (LE::GetHalfSize(*selected, half)) {
                char size[64];
                if (sphere) std::snprintf(size, sizeof(size), "R %d", half.x);
                else std::snprintf(size, sizeof(size), "%d x %d x %d", half.x * 2, half.y * 2, half.z * 2);
                DrawLabel(draw, ImVec2(center.x + 14.0f, center.y + 10.0f), size);
            }
        }
        else {
            DrawLabel(draw, ImVec2(center.x + 12.0f, center.y - 8.0f),
                      Text("The game keeps this model's size; zones and areas can be resized.", "3E_LE_NOSCALE"));
        }
    }

    // Mouse: start a gizmo drag, or pick an object.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse && g_drag == DragMode::None) {
        if (gizmo && hoveredAxis >= 0) {
            g_dragMouseStart = mouse;
            g_dragStartPos = selected->root->pos;
            for (int a = 0; a < 3; ++a) g_dragAxisScreen[a] = axes[a].valid ? axes[a].perUnit : ImVec2(0.0f, 0.0f);
            if (g_tool == Tool::Move) {
                g_drag = hoveredAxis == 3 ? DragMode::PlaneXZ : static_cast<DragMode>(static_cast<int>(DragMode::AxisX) + hoveredAxis);
            }
            else if (g_tool == Tool::Rotate) {
                g_drag = DragMode::Rotate;
                g_dragStartYaw = LE::GetYaw(*selected);
                g_dragStartAngle = std::atan2(mouse.y - center.y, mouse.x - center.x);
                // Which way the facing turns on screen when the yaw grows.
                ImVec2 p0, p1;
                g_rotateSign = 1.0f;
                if (Project(Offset(gizmoAnchor, Forward(g_dragStartYaw, 400.0f).x, 0.0f, Forward(g_dragStartYaw, 400.0f).z), p0)
                    && Project(Offset(gizmoAnchor, Forward(g_dragStartYaw + 0x800, 400.0f).x, 0.0f, Forward(g_dragStartYaw + 0x800, 400.0f).z), p1)) {
                    const f32 a0 = std::atan2(p0.y - center.y, p0.x - center.x);
                    f32 a1 = std::atan2(p1.y - center.y, p1.x - center.x) - a0;
                    while (a1 > 3.14159265f) a1 -= 6.2831853f;
                    while (a1 < -3.14159265f) a1 += 6.2831853f;
                    g_rotateSign = a1 >= 0.0f ? 1.0f : -1.0f;
                }
            }
            else {
                g_drag = hoveredAxis == 3 ? DragMode::ScaleAll : static_cast<DragMode>(static_cast<int>(DragMode::ScaleX) + hoveredAxis);
                LE::GetHalfSize(*selected, g_dragStartHalf);
            }
            LE::BeginEdit(*selected);
        }
        else if (hovered >= 0) {
            Select(objects[hovered]);
        }
        else {
            g_hasSelection = false;
        }
    }

    // Mouse: continue a gizmo drag.
    if (selected && g_drag != DragMode::None && g_drag != DragMode::Look) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const bool rebuild = g_drag != DragMode::ScaleX && g_drag != DragMode::ScaleY && g_drag != DragMode::ScaleZ
                && g_drag != DragMode::ScaleAll;
            g_drag = DragMode::None;
            MarkChanged();
            if (rebuild) LE::RespawnLive(*selected); // rebuild the model where it was dropped / how it faces
        }
        else {
            const ImVec2 d(mouse.x - g_dragMouseStart.x, mouse.y - g_dragMouseStart.y);
            if (g_drag == DragMode::Rotate) {
                f32 delta = std::atan2(mouse.y - center.y, mouse.x - center.x) - g_dragStartAngle;
                while (delta > 3.14159265f) delta -= 6.2831853f;
                while (delta < -3.14159265f) delta += 6.2831853f;
                f32 yaw = static_cast<f32>(g_dragStartYaw) + g_rotateSign * delta * (65536.0f / 6.2831853f);
                if (g_snap) {
                    const f32 step = 65536.0f / 24.0f; // 15 degrees
                    yaw = std::round(yaw / step) * step;
                }
                LE::SetYaw(*selected, static_cast<s32>(std::lround(yaw)));
            }
            else if (g_drag == DragMode::ScaleAll) {
                const f32 factor = std::clamp(std::exp(-d.y * 0.006f), 0.05f, 20.0f);
                LVector half = { static_cast<s32>(g_dragStartHalf.x * factor), static_cast<s32>(g_dragStartHalf.y * factor),
                                 static_cast<s32>(g_dragStartHalf.z * factor) };
                if (g_snap) { half.x = Snap(half.x); half.y = Snap(half.y); half.z = Snap(half.z); }
                LE::SetHalfSize(*selected, half);
            }
            else if (g_drag == DragMode::ScaleX || g_drag == DragMode::ScaleY || g_drag == DragMode::ScaleZ) {
                const int axis = static_cast<int>(g_drag) - static_cast<int>(DragMode::ScaleX);
                const ImVec2 sv = g_dragAxisScreen[axis];
                const f32 len2 = sv.x * sv.x + sv.y * sv.y;
                if (len2 > 1e-6f) {
                    const s32 t = static_cast<s32>(std::clamp((d.x * sv.x + d.y * sv.y) / len2, -50000.0f, 50000.0f));
                    LVector half = g_dragStartHalf;
                    if (axis == 0) half.x = Snap(g_dragStartHalf.x + t);
                    if (axis == 1) half.y = Snap(g_dragStartHalf.y + t);
                    if (axis == 2) half.z = Snap(g_dragStartHalf.z + t);
                    LE::SetHalfSize(*selected, half);
                }
            }
            else {
                LVector target = g_dragStartPos;
                if (g_drag == DragMode::PlaneXZ) {
                    const ImVec2 u = g_dragAxisScreen[0];
                    const ImVec2 v = g_dragAxisScreen[2];
                    const f32 det = u.x * v.y - u.y * v.x;
                    if (std::fabs(det) > 1e-4f) {
                        const f32 ka = (d.x * v.y - d.y * v.x) / det;
                        const f32 kb = (u.x * d.y - u.y * d.x) / det;
                        target.x = Snap(g_dragStartPos.x + static_cast<s32>(std::clamp(ka, -50000.0f, 50000.0f)));
                        target.z = Snap(g_dragStartPos.z + static_cast<s32>(std::clamp(kb, -50000.0f, 50000.0f)));
                    }
                }
                else {
                    const int axis = static_cast<int>(g_drag) - static_cast<int>(DragMode::AxisX);
                    const ImVec2 sv = g_dragAxisScreen[axis];
                    const f32 len2 = sv.x * sv.x + sv.y * sv.y;
                    if (len2 > 1e-6f) {
                        const f32 t = std::clamp((d.x * sv.x + d.y * sv.y) / len2, -50000.0f, 50000.0f);
                        if (axis == 0) target.x = Snap(g_dragStartPos.x + static_cast<s32>(t));
                        if (axis == 1) target.y = Snap(g_dragStartPos.y + static_cast<s32>(t * LE::GetEditorCamera().upSign));
                        if (axis == 2) target.z = Snap(g_dragStartPos.z + static_cast<s32>(t));
                    }
                }
                LE::MoveObject(*selected, target);
            }
        }
    }
}

// ---------------------------------------------------------------- actions

// Where new objects go: the point on Jackie's floor level that the camera looks
// at, or a point in front of the camera.
LVector PlacementPoint() {
    const LE::EditorCamera& cam = LE::GetEditorCamera();
    LVector point = LE::GetPlacementPoint();
    if (Player::s_player) {
        const LVector jackie = LE::GetJackiePosition();
        f32 fx, fy, fz;
        LE::GetCameraForward(fx, fy, fz);
        const f32 floorY = static_cast<f32>(jackie.y);
        if (cam.valid && !LE::IsPlayMode() && std::fabs(fy) > 0.05f) {
            const f32 t = (floorY - cam.y) / fy;
            if (t > 100.0f && t < 12000.0f) {
                point = { static_cast<s32>(cam.x + fx * t), static_cast<s32>(floorY), static_cast<s32>(cam.z + fz * t) };
            }
            else point.y = jackie.y;
        }
        else if (LE::IsPlayMode() || !cam.valid) {
            point = { jackie.x + 300, jackie.y, jackie.z };
        }
        else point.y = jackie.y;
    }
    point.x = Snap(point.x);
    point.z = Snap(point.z);
    return point;
}

bool DuplicateSelected(const std::vector<WDBParameterObject>& objects, bool atCamera) {
    const WDBParameterObject* selected = FindSelected(objects);
    if (!selected || !LE::CanDuplicate(*selected)) return false;
    LVector pos = selected->root->pos;
    if (atCamera) {
        const LVector place = PlacementPoint();
        pos.x = place.x;
        pos.z = place.z;
        if (LE::GetCategory(*selected) != LE::Category::Zone) pos.y = place.y;
    }
    else {
        pos.x += 128;
    }
    WDBParameterObject created;
    if (!LE::AddCopyOf(*selected, pos, created)) return false;
    Select(created);
    MarkChanged();
    return true;
}

void DeleteSelected(const std::vector<WDBParameterObject>& objects) {
    const WDBParameterObject* selected = FindSelected(objects);
    if (!selected) return;
    if (!LE::CanDelete(*selected)) {
        SetStatus(Text("This kind of object cannot be deleted.", "3E_LE_NODELETE"), true);
        return;
    }
    LE::DeleteObject(*selected);
    MarkChanged();
}

void Save(bool apply) {
    std::string path, error;
    u32 count = 0;
    if (!LE::SaveMod(g_modName, path, count, error)) {
        SetStatus(error, true);
        return;
    }
    g_dirty = false;
    if (count == 0) SetStatus(Text("No changes: this level is back to the original.", "3E_LE_NOCHANGE"), false);
    else SetStatus(Format("Saved %d object(s) to %s (editing folder). Export to mods to use it in the game.", "3E_LE_SAVED",
                          static_cast<int>(count), path.c_str()), false);
    if (apply && !LE::ReloadCurrentPetal()) {
        SetStatus(Text("Saved, but the level could not be reloaded now.", "3E_LE_NORELOAD"), true);
    }
}

void Nudge(const std::vector<WDBParameterObject>& objects, s32 dx, s32 dy, s32 dz) {
    const WDBParameterObject* selected = FindSelected(objects);
    if (!selected || LE::IsDeleted(*selected)) return;
    const s32 step = g_snap ? std::max(g_snapSize, 1) : 16;
    LE::BeginEdit(*selected);
    const LVector p = selected->root->pos;
    LE::MoveObject(*selected, { p.x + dx * step, p.y + dy * step, p.z + dz * step });
    MarkChanged();
}

void RunPendingAction(const std::vector<WDBParameterObject>& objects) {
    const PendingAction action = g_pendingAction;
    g_pendingAction = PendingAction::None;
    if (action == PendingAction::None) return;
    const WDBParameterObject* selected = FindSelected(objects);
    if (!selected) return;
    switch (action) {
    case PendingAction::Duplicate:
        DuplicateSelected(objects, false);
        break;
    case PendingAction::Delete:
        DeleteSelected(objects);
        break;
    case PendingAction::Revert:
        LE::RevertObject(*selected);
        MarkChanged();
        break;
    case PendingAction::ToJackie: {
        const WDBParameterObject object = *selected;
        LE::BeginEdit(object);
        LE::MoveObject(object, LE::GetJackiePosition());
        LE::RespawnLive(object);
        MarkChanged();
        break;
    }
    default:
        break;
    }
}

void HandleShortcuts(const std::vector<WDBParameterObject>& objects) {
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput || g_drag == DragMode::Look) return;
    const bool ctrl = io.KeyCtrl;
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, false) && !ctrl) {
        LE::SetPlayMode(!LE::IsPlayMode());
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F1, false)) g_showHelp = !g_showHelp;
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
        if (io.KeyShift ? LE::Redo() : LE::Undo()) MarkChanged();
    }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Y, false)) {
        if (LE::Redo()) MarkChanged();
    }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_D, false)) DuplicateSelected(objects, false);
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) Save(false);
    if (ImGui::IsKeyPressed(ImGuiKey_F5, false)) Save(true);
    if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) DeleteSelected(objects);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) g_hasSelection = false;
    if (LE::IsPlayMode()) return; // keys belong to Jackie in play mode
    if (!ctrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
        if (const WDBParameterObject* selected = FindSelected(objects)) LE::FocusCameraOn(selected->root->pos);
    }
    if (!ctrl && ImGui::IsKeyPressed(ImGuiKey_W, false)) g_tool = Tool::Move;
    if (!ctrl && ImGui::IsKeyPressed(ImGuiKey_E, false)) g_tool = Tool::Rotate;
    if (!ctrl && ImGui::IsKeyPressed(ImGuiKey_R, false)) g_tool = Tool::Scale;
    if (!ctrl && ImGui::IsKeyPressed(ImGuiKey_Space, false)) LE::SetFreeze(!LE::IsFreezeEnabled());
    if (io.WantCaptureKeyboard) return; // arrows navigate ImGui windows when one has focus
    const f32 up = LE::GetEditorCamera().upSign;
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) Nudge(objects, -1, 0, 0);
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) Nudge(objects, 1, 0, 0);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) Nudge(objects, 0, 0, 1);
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) Nudge(objects, 0, 0, -1);
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) Nudge(objects, 0, up > 0 ? 1 : -1, 0);
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) Nudge(objects, 0, up > 0 ? -1 : 1, 0);
}

// ---------------------------------------------------------------- windows

void DrawSavePopup();

void DrawToolbar(const std::vector<WDBParameterObject>& objects) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x * 0.5f, viewport->Pos.y + 24.0f), ImGuiCond_FirstUseEver,
                            ImVec2(0.5f, 0.0f));
    KeepInGameWindow();
    if (!ImGui::Begin(Label("Level Editor", "3E_LE_TAB", "3E_LE_Toolbar").c_str(), nullptr,
                      ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }

    const bool playing = LE::IsPlayMode();
    ImGui::PushStyleColor(ImGuiCol_Button, playing ? ImVec4(0.15f, 0.55f, 0.2f, 1.0f) : ImVec4(0.2f, 0.35f, 0.7f, 1.0f));
    if (ImGui::Button(playing ? Label("Back to editor camera (Tab)", "3E_LE_EDITCAM", "3E_LE_PlayBtn").c_str()
                              : Label("Play as Jackie (Tab)", "3E_LE_PLAY", "3E_LE_PlayBtn").c_str())) {
        LE::SetPlayMode(!playing);
    }
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140.0f);
    if (ImGui::InputText(Label("Project", "3E_LE_MODNAME", "3E_LE_ModName").c_str(), g_modName, sizeof(g_modName))) {
        LE::SetProject(g_modName);
    }
    ImGui::SameLine();
    if (ImGui::Button(Label("Save...", "3E_LE_SAVEAS", "3E_LE_Save").c_str())) g_openSavePopup = true;
    ImGui::SameLine();
    if (ImGui::Button(Label("Apply (save + reload)", "3E_LE_APPLY", "3E_LE_Apply").c_str())) Save(true);
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.4f, 0.05f, 1.0f));
    if (ImGui::Button(Label("Export to mods", "3E_LE_EXPORT", "3E_LE_Export").c_str())) ExportCurrent();
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::BeginDisabled(!LE::CanUndo());
    if (ImGui::ArrowButton("##undo", ImGuiDir_Left) || false) {
        if (LE::Undo()) MarkChanged();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", Text("Undo (Ctrl+Z)", "3E_LE_UNDO").c_str());
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!LE::CanRedo());
    if (ImGui::ArrowButton("##redo", ImGuiDir_Right)) {
        if (LE::Redo()) MarkChanged();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", Text("Redo (Ctrl+Y)", "3E_LE_REDO").c_str());
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.6f, 0.2f, 0.15f, 1.0f));
    if (ImGui::Button(Label("Restore original", "3E_LE_RESTORE", "3E_LE_Restore").c_str())) ImGui::OpenPopup("3E_LE_RestorePopup");
    ImGui::PopStyleColor();
    if (ImGui::BeginPopup("3E_LE_RestorePopup")) {
        ImGui::TextUnformatted(Text("Return this level part to the original game? Your edits in this mod are removed.", "3E_LE_RESTOREQ").c_str());
        ImGui::Checkbox(Label("All levels of this mod", "3E_LE_RESTOREALL", "3E_LE_RestoreAll").c_str(), &g_restoreWholeMod);
        if (ImGui::Button(Label("Yes, restore", "3E_LE_RESTOREYES", "3E_LE_RestoreYes").c_str())) {
            std::string message;
            if (LE::RestoreOriginal(g_modName, g_restoreWholeMod, message)) {
                g_hasSelection = false;
                g_dirty = false;
                SetStatus(Text("Restored to the original game.", "3E_LE_RESTORED"), false);
            }
            else SetStatus(message, true);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(Label("Cancel", "3E_LE_CANCEL", "3E_LE_Cancel").c_str())) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    DrawSavePopup();
    ImGui::SameLine();
    if (ImGui::Button(Label("Discard", "3E_LE_DISCARD", "3E_LE_Discard").c_str())) {
        if (LE::ReloadCurrentPetal()) {
            g_dirty = false;
            SetStatus(Text("Unsaved changes discarded.", "3E_LE_DISCARDED"), false);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(Label("Exit editor", "3E_LE_EXIT", "3E_LE_Exit").c_str())) RequestExit();
    ImGui::SameLine();
    if (ImGui::Button(Label("Shortcuts (F1)", "3E_LE_HELPBTN", "3E_LE_HelpBtn").c_str())) g_showHelp = !g_showHelp;

    // Tools: move / rotate / resize.
    {
        const struct { Tool tool; const char* english; const char* token; const char* id; } tools[] = {
            { Tool::Move, "Move (W)", "3E_LE_T_MOVE", "3E_LE_TMove" },
            { Tool::Rotate, "Rotate (E)", "3E_LE_T_ROTATE", "3E_LE_TRotate" },
            { Tool::Scale, "Resize (R)", "3E_LE_T_SCALE", "3E_LE_TScale" },
        };
        for (const auto& t : tools) {
            const bool on = g_tool == t.tool;
            ImGui::PushStyleColor(ImGuiCol_Button, on ? ImVec4(0.85f, 0.55f, 0.1f, 1.0f) : ImVec4(0.25f, 0.25f, 0.3f, 1.0f));
            if (ImGui::Button(Label(t.english, t.token, t.id).c_str())) g_tool = t.tool;
            ImGui::PopStyleColor();
            ImGui::SameLine();
        }
        bool freeze = LE::IsFreezeEnabled();
        if (ImGui::Checkbox(Label("Freeze level (Space)", "3E_LE_FREEZE", "3E_LE_Freeze").c_str(), &freeze)) LE::SetFreeze(freeze);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Text("View only: nobody moves, fights or appears while you edit. Tab plays the level.", "3E_LE_FREEZETIP").c_str());
        ImGui::SameLine();
        ImGui::Checkbox(Label("Story lines", "3E_LE_LINKS", "3E_LE_Links").c_str(), &g_showLinks);
        ImGui::SameLine();
        ImGui::Checkbox(Label("All story lines", "3E_LE_ALLLINKS", "3E_LE_AllLinks").c_str(), &g_showAllLinks);
        ImGui::SameLine();
        ImGui::Checkbox(Label("Hidden characters", "3E_LE_GHOSTS", "3E_LE_Ghosts").c_str(), &g_showGhosts);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Text("Characters that enter later are drawn as figures where they will stand.", "3E_LE_GHOSTTIP").c_str());
        ImGui::SameLine();
        ImGui::Checkbox(Label("Scenario window", "3E_LE_SCENWIN", "3E_LE_ScenWinChk").c_str(), &g_showScenario);
    }
    ImGui::Checkbox(Label("Snap", "3E_LE_SNAP", "3E_LE_Snap").c_str(), &g_snap);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    ImGui::InputInt("##snapsize", &g_snapSize, 0);
    g_snapSize = std::clamp(g_snapSize, 1, 4096);
    ImGui::SameLine();
    ImGui::Checkbox(Label("Labels", "3E_LE_LABELS", "3E_LE_Labels").c_str(), &g_showLabels);
    ImGui::SameLine();
    ImGui::Checkbox(Label("Icons", "3E_LE_ICONS", "3E_LE_Icons").c_str(), &g_showIcons);
    ImGui::SameLine();
    ImGui::Checkbox(Label("Zone boxes", "3E_LE_ZONES", "3E_LE_Zones").c_str(), &g_showZones);
    ImGui::SameLine();
    if (ImGui::Button(Label("Show...", "3E_LE_SHOW", "3E_LE_Show").c_str())) ImGui::OpenPopup("3E_LE_ShowPopup");
    if (ImGui::BeginPopup("3E_LE_ShowPopup")) {
        for (int c = 0; c < 11; ++c) {
            ImGui::Checkbox(CategoryLabel(static_cast<LE::Category>(c)).c_str(), &g_categoryVisible[c]);
        }
        ImGui::EndPopup();
    }

    if (g_changedRefreshFrames-- <= 0) {
        g_cachedChanged = LE::CountChanged();
        g_changedRefreshFrames = 20;
    }
    const LE::EditorCamera& cam = LE::GetEditorCamera();
    ImGui::TextDisabled("%s", Format("Level %d part %u  |  %d object(s)  |  %d change(s)  |  camera speed %d", "3E_LE_INFO",
                                     static_cast<int>(LE::CapturedLevelID()), static_cast<unsigned>(LE::CapturedPetalIndex() + 1),
                                     static_cast<int>(objects.size()), static_cast<int>(g_cachedChanged),
                                     static_cast<int>(cam.speed)).c_str());
    if (playing) {
        ImGui::TextColored(ImVec4(0.5f, 1.0f, 0.5f, 1.0f), "%s",
                           Text("Play mode: Jackie is yours. Press Tab to go back to the editor camera.", "3E_LE_PLAYING").c_str());
    }
    else {
        ImGui::TextDisabled("%s", Text("Hold right mouse: look + W A S D / Q E fly | Click a model to select | Drag arrows to move | "
                                       "W move / E rotate / R resize | Del | Ctrl+D | Ctrl+Z | Space freeze | F focus | Tab play | F1 all shortcuts",
                                       "3E_LE_HELP").c_str());
    }
    if (!g_status.empty()) {
        ImGui::TextColored(g_statusIsError ? ImVec4(1.0f, 0.4f, 0.4f, 1.0f) : ImVec4(0.5f, 1.0f, 0.5f, 1.0f), "%s",
                           g_status.c_str());
    }
    ImGui::End();
}

// Drawn inside the toolbar window (popups belong to the window that opens them).
void DrawSavePopup() {
    if (g_openSavePopup) {
        ImGui::OpenPopup("3E_LE_SavePopup");
        g_openSavePopup = false;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowViewport(viewport->ID);
    if (!ImGui::BeginPopup("3E_LE_SavePopup", ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "%s", Text("Save level", "3E_LE_SAVETITLE").c_str());
    ImGui::TextUnformatted(Text("Where do you want to save your changes?", "3E_LE_SAVEQ").c_str());
    ImGui::Separator();
    ImGui::TextDisabled("%s", Format("Project: %s", "3E_LE_SAVEPROJ", g_modName).c_str());
    if (ImGui::Button(Label("Save on this level", "3E_LE_SAVESAME", "3E_LE_SaveSame").c_str(), ImVec2(320.0f, 32.0f))) {
        Save(false);
        ImGui::CloseCurrentPopup();
    }
    ImGui::Spacing();
    ImGui::TextUnformatted(Text("Or save as a new level (a separate copy; the level above stays as it is):", "3E_LE_SAVENEWQ").c_str());
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputText(Label("Name", "3E_LE_SAVENAME", "3E_LE_SaveName").c_str(), g_saveAsName, sizeof(g_saveAsName));
    ImGui::SameLine();
    if (ImGui::Button(Label("Save as new level", "3E_LE_SAVENEW", "3E_LE_SaveNew").c_str())) {
        if (!LE::IsValidModName(g_saveAsName)) {
            SetStatus(Text("Use letters, numbers, - and _ for the name.", "3E_LE_BADNAME"), true);
        }
        else {
            SetProjectName(g_saveAsName);
            Save(false);
            if (!g_statusIsError) {
                SetStatus(Format("Saved as the new level \"%s\". Export it to mods to play it.", "3E_LE_SAVEDNEW", g_saveAsName), false);
            }
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::Spacing();
    if (ImGui::Button(Label("Cancel", "3E_LE_CANCEL", "3E_LE_Cancel").c_str())) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// One clickable line of the story: clicking selects the other object.
void ScenarioLine(const LE::ScenarioLink& link, const std::vector<WDBParameterObject>& objects, int other, int id) {
    ImGui::PushID(id);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(LinkColor(link.kind)));
    ImGui::Bullet();
    ImGui::SameLine();
    const std::string sentence = LinkSentence(link, objects);
    ImGui::TextWrapped("%s", sentence.c_str());
    if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(lo.x, hi.y), hi, LinkColor(link.kind));
    }
    if (ImGui::IsItemClicked() && other >= 0) Select(objects[other]);
    ImGui::PopStyleColor();
    ImGui::PopID();
}

void SelectableObject(const std::vector<WDBParameterObject>& objects, int index, int id) {
    ImGui::PushID(id);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(CategoryColor(LE::GetCategory(objects[index]))));
    const std::string line = std::string(ObjectName(objects, index)) + "  (" + LE::DescribeObject(objects[index]) + ")";
    if (ImGui::Selectable(line.c_str(), IsSelected(objects[index]), ImGuiSelectableFlags_AllowDoubleClick)) {
        Select(objects[index]);
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) LE::FocusCameraOn(objects[index].root->pos);
    }
    ImGui::PopStyleColor();
    ImGui::PopID();
}

void DrawOtherLinksImpl(const std::vector<WDBParameterObject>& objects, int& id);
void DrawOtherLinks(const std::vector<WDBParameterObject>& objects, int& id) { DrawOtherLinksImpl(objects, id); }

void DrawScenario(const std::vector<WDBParameterObject>& objects) {
    if (!g_showScenario) return;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + 10.0f, viewport->Pos.y + 610.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(300.0f, std::max(200.0f, viewport->Size.y - 620.0f)), ImGuiCond_FirstUseEver);
    KeepInGameWindow();
    if (!ImGui::Begin(Label("Scenario", "3E_LE_SCENARIO", "3E_LE_ScenWin").c_str(), &g_showScenario)) {
        ImGui::End();
        return;
    }
    int id = 0;
    const int selected = SelectedIndex(objects);
    if (selected >= 0) {
        ImGui::SeparatorText(Format("Story of %s", "3E_LE_STORYOF", ObjectName(objects, selected)).c_str());
        bool any = false;
        for (const LE::ScenarioLink& link : g_links) {
            if (link.from != selected && link.to != selected) continue;
            ScenarioLine(link, objects, link.from == selected ? link.to : link.from, ++id);
            any = true;
        }
        if (!any) ImGui::TextDisabled("%s", Text("Nothing in the level is tied to this object.", "3E_LE_NOSTORY").c_str());
    }

    ImGui::TextDisabled("%s", Text("The level, scene by scene, is in the Level map tab.", "3E_LE_SEEMAP").c_str());
    // Everything else: triggers, teleports, door destinations...
    DrawOtherLinks(objects, id);
    ImGui::End();
}

// Who fights in a zone, who comes in, what opens when it is cleared.
void DrawZoneTree(const std::vector<WDBParameterObject>& objects, int z, int& id) {
    {
        const WDBParameterObject& zone = objects[z];
        std::vector<int> members, generators, doors;
        for (const LE::ScenarioLink& link : g_links) {
            if (link.to != z) continue;
            if (link.kind == LE::LinkKind::Zone) members.push_back(link.from);
            else if (link.kind == LE::LinkKind::GeneratorZone) generators.push_back(link.from);
            else if (link.kind == LE::LinkKind::DoorUnlock) doors.push_back(link.from);
        }
        const std::string header = Format("Zone %s: %d character(s)", "3E_LE_ZONEHDR", ObjectName(objects, z),
                                          static_cast<int>(members.size())) + "###zone" + std::to_string(z);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(IM_COL32(255, 160, 40, 255)));
        const bool open = ImGui::TreeNodeEx(header.c_str(), IsSelected(zone) ? ImGuiTreeNodeFlags_DefaultOpen : 0);
        ImGui::PopStyleColor();
        if (ImGui::IsItemClicked()) Select(zone);
        if (!open) return;
        for (int m : members) SelectableObject(objects, m, ++id);
        for (int g : generators) {
            for (const LE::ScenarioLink& link : g_links) {
                if (link.from == g && link.to == z && link.kind == LE::LinkKind::GeneratorZone) ScenarioLine(link, objects, g, ++id);
            }
        }
        if (doors.empty()) ImGui::TextDisabled("%s", Text("Clearing this zone opens nothing.", "3E_LE_ZONENODOOR").c_str());
        for (int d : doors) {
            for (const LE::ScenarioLink& link : g_links) {
                if (link.from == d && link.to == z && link.kind == LE::LinkKind::DoorUnlock) ScenarioLine(link, objects, d, ++id);
            }
        }
        ImGui::TreePop();
    }
}

void DrawOtherLinksImpl(const std::vector<WDBParameterObject>& objects, int& id) {
    std::vector<const LE::ScenarioLink*> others;
    for (const LE::ScenarioLink& link : g_links) {
        if (link.kind != LE::LinkKind::Zone && link.kind != LE::LinkKind::GeneratorZone && link.kind != LE::LinkKind::DoorUnlock) {
            others.push_back(&link);
        }
    }
    if (!others.empty()) {
        const std::string header = Format("Other links (%d)", "3E_LE_OTHERLINKS", static_cast<int>(others.size())) + "###others";
        if (ImGui::TreeNode(header.c_str())) {
            for (const LE::ScenarioLink* link : others) ScenarioLine(*link, objects, link->to, ++id);
            ImGui::TreePop();
        }
    }
}

void RequestLoad(int choiceIndex);
bool ChoiceIsLoaded(int choiceIndex);

void DrawLayers() {
    if (!ImGui::CollapsingHeader(Label("Layers", "3E_LE_LAYERS", "3E_LE_Layers").c_str())) return;
    for (int c = 0; c < 11; ++c) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(CategoryColor(static_cast<LE::Category>(c))));
        ImGui::Checkbox((CategoryLabel(static_cast<LE::Category>(c)) + "##layer" + std::to_string(c)).c_str(), &g_categoryVisible[c]);
        ImGui::PopStyleColor();
        if (c % 2 == 0 && c < 10) ImGui::SameLine(150.0f);
    }
    ImGui::Separator();
    ImGui::Checkbox(Label("Zone boxes", "3E_LE_ZONES", "3E_LE_LZones").c_str(), &g_showZones);
    ImGui::SameLine(150.0f);
    ImGui::Checkbox(Label("Labels", "3E_LE_LABELS", "3E_LE_LLabels").c_str(), &g_showLabels);
    ImGui::Checkbox(Label("Story lines", "3E_LE_LINKS", "3E_LE_LLinks").c_str(), &g_showLinks);
    ImGui::SameLine(150.0f);
    ImGui::Checkbox(Label("All story lines", "3E_LE_ALLLINKS", "3E_LE_LAllLinks").c_str(), &g_showAllLinks);
    ImGui::Checkbox(Label("Hidden characters", "3E_LE_GHOSTS", "3E_LE_LGhosts").c_str(), &g_showGhosts);
    ImGui::SameLine(150.0f);
    ImGui::Checkbox(Label("Icons", "3E_LE_ICONS", "3E_LE_LIcons").c_str(), &g_showIcons);
}

void DrawSceneObjects(const std::vector<WDBParameterObject>& objects, const LE::LevelScene& scene, int& id) {
    std::vector<int> byCategory[11];
    for (int index : scene.objects) {
        if (LE::IsDeleted(objects[index]) && LE::IsAdded(objects[index])) continue;
        byCategory[CategoryIndex(LE::GetCategory(objects[index]))].push_back(index);
    }
    for (int c = 0; c < 11; ++c) {
        if (byCategory[c].empty()) continue;
        const LE::Category category = static_cast<LE::Category>(c);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(CategoryColor(category)));
        const std::string header = CategoryLabel(category) + " (" + std::to_string(byCategory[c].size()) + ")###sc"
                                   + std::to_string(++id);
        const bool open = ImGui::TreeNode(header.c_str());
        ImGui::PopStyleColor();
        if (!open) continue;
        for (int index : byCategory[c]) SelectableObject(objects, index, ++id);
        ImGui::TreePop();
    }
}

void DrawSceneExit(const std::vector<WDBParameterObject>& objects, const LE::SceneExit& exit, int& id) {
    ImGui::PushID(++id);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.4f, 1.0f, 0.5f, 1.0f));
    const std::string head = Format("-> to scene %d (block %d)", "3E_LE_EXITTO", exit.toScene + 1, static_cast<int>(exit.toBlock));
    if (ImGui::Selectable(head.c_str())) FocusScene(exit.toScene);
    ImGui::PopStyleColor();
    ImGui::Indent();
    auto line = [&](int index, const std::string& text) {
        if (index < 0) return;
        if (ImGui::Selectable((text + "##x" + std::to_string(++id)).c_str(), IsSelected(objects[index]))) Select(objects[index]);
    };
    line(exit.door, Format("Door: %s", "3E_LE_X_DOOR", ObjectName(objects, exit.door >= 0 ? exit.door : 0)));
    line(exit.zone, Format("Opens when zone %s is cleared", "3E_LE_X_ZONE", ObjectName(objects, exit.zone >= 0 ? exit.zone : 0)));
    line(exit.trigger, Format("Switched by: %s", "3E_LE_X_TRIG", ObjectName(objects, exit.trigger >= 0 ? exit.trigger : 0)));
    line(exit.teleporter, Format("Teleporter: %s", "3E_LE_X_TELE", ObjectName(objects, exit.teleporter)));
    line(exit.target, Format("Lands at: %s", "3E_LE_X_TARGET", ObjectName(objects, exit.target)));
    ImGui::Unindent();
    ImGui::PopID();
}

void DrawLevelMap(const std::vector<WDBParameterObject>& objects) {
    // The level's parts: the game loads one at a time.
    int loaded = -1;
    const int levelCount = static_cast<int>(sizeof(kLevels) / sizeof(kLevels[0]));
    for (int i = 0; i < levelCount; ++i) {
        if (ChoiceIsLoaded(i)) loaded = i;
    }
    if (loaded >= 0) {
        const int first = loaded < 20 ? (loaded / 4) * 4 : loaded;
        const int count = loaded < 20 ? 4 : 1;
        ImGui::TextUnformatted(Text("Parts of this level:", "3E_LE_PARTS").c_str());
        ImGui::BeginDisabled(g_dirty);
        for (int i = first; i < first + count; ++i) {
            if (i > first) ImGui::SameLine();
            const bool current = i == loaded;
            if (current) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.55f, 0.1f, 1.0f));
            if (ImGui::Button(kLevels[i].label) && !current) {
                g_levelChoice = i;
                RequestLoad(i);
            }
            if (current) ImGui::PopStyleColor();
        }
        ImGui::EndDisabled();
        if (g_dirty) ImGui::TextDisabled("%s", Text("Save before moving to another part.", "3E_LE_PARTSAVE").c_str());
    }
    ImGui::Separator();
    if (g_scenes.empty()) {
        ImGui::TextDisabled("%s", Text("No blocks are loaded for this part.", "3E_LE_NOSCENES").c_str());
        DrawLayers();
        return;
    }
    ImGui::Checkbox(Label("Show only the chosen scene", "3E_LE_ISOLATE", "3E_LE_Isolate").c_str(), &g_isolateScene);
    ImGui::SameLine();
    if (ImGui::SmallButton(Label("Whole part", "3E_LE_WHOLEPART", "3E_LE_WholePart").c_str())) {
        g_activeScene = -1;
        g_isolateScene = false;
        LVector lo = g_scenes[0].min, hi = g_scenes[0].max;
        for (const LE::LevelScene& scene : g_scenes) {
            lo = { std::min(lo.x, scene.min.x), std::min(lo.y, scene.min.y), std::min(lo.z, scene.min.z) };
            hi = { std::max(hi.x, scene.max.x), std::max(hi.y, scene.max.y), std::max(hi.z, scene.max.z) };
        }
        LE::FocusCameraOnBox(lo, hi);
    }
    ImGui::TextUnformatted(Format("Scenes in this part: %d", "3E_LE_SCENES", static_cast<int>(g_scenes.size())).c_str());

    g_hoverScene = -1;
    int id = 1000;
    for (int s = 0; s < static_cast<int>(g_scenes.size()); ++s) {
        const LE::LevelScene& scene = g_scenes[s];
        const std::string header = Format("Scene %d - blocks %d-%d - %d enemies - %d zones", "3E_LE_SCENEHDR", s + 1,
                                          static_cast<int>(scene.blocks.front()), static_cast<int>(scene.blocks.back()),
                                          scene.enemies, scene.zones)
                                   + "###scene" + std::to_string(s);
        const bool active = s == g_activeScene;
        if (active) ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.1f, 0.5f, 0.65f, 1.0f));
        if (g_openSceneRequest >= 0) ImGui::SetNextItemOpen(s == g_openSceneRequest);
        const bool open = ImGui::CollapsingHeader(header.c_str(), active ? ImGuiTreeNodeFlags_DefaultOpen : 0);
        if (active) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) g_hoverScene = s;
        if (ImGui::IsItemClicked()) g_activeScene = s;
        if (!open) continue;
        ImGui::PushID(s);
        if (ImGui::Button(Label("Go to scene", "3E_LE_GOSCENE", "3E_LE_GoScene").c_str())) FocusScene(s);
        for (int from : scene.entries) {
            ImGui::TextDisabled("%s", Format("Entered from scene %d", "3E_LE_FROMSCENE", from + 1).c_str());
        }
        // Fight zones of the scene.
        bool anyZone = false;
        for (int index : scene.objects) {
            const WDBParameterObject& zone = objects[index];
            if (LE::GetCategory(zone) != LE::Category::Zone || zone.root->subType != 300 || LE::IsDeleted(zone)) continue;
            if (!anyZone) ImGui::SeparatorText(Text("Fight zones", "3E_LE_ZONESIN").c_str());
            anyZone = true;
            DrawZoneTree(objects, index, id);
        }
        ImGui::SeparatorText(Text("Exits", "3E_LE_EXITS").c_str());
        if (scene.exits.empty()) ImGui::TextDisabled("%s", Text("No exit: the part ends here.", "3E_LE_NOEXIT").c_str());
        for (const LE::SceneExit& exit : scene.exits) DrawSceneExit(objects, exit, id);
        ImGui::SeparatorText(Text("In this scene", "3E_LE_CONTENTS").c_str());
        DrawSceneObjects(objects, scene, id);
        ImGui::PopID();
    }
    g_openSceneRequest = -1;
    ImGui::Separator();
    DrawLayers();
}

void DrawOutliner(const std::vector<WDBParameterObject>& objects) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + 10.0f, viewport->Pos.y + 140.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(300.0f, 460.0f), ImGuiCond_FirstUseEver);
    KeepInGameWindow();
    if (!ImGui::Begin(Label("Level", "3E_LE_LEVELWIN", "3E_LE_Outliner").c_str())) {
        ImGui::End();
        return;
    }
    if (!ImGui::BeginTabBar("##leveltabs")) {
        ImGui::End();
        return;
    }
    if (ImGui::BeginTabItem(Label("Level map", "3E_LE_MAPTAB", "3E_LE_MapTab").c_str())) {
        DrawLevelMap(objects);
        ImGui::EndTabItem();
    }
    if (!ImGui::BeginTabItem(Label("Objects", "3E_LE_OUTLINER", "3E_LE_ObjTab").c_str())) {
        ImGui::EndTabBar();
        ImGui::End();
        return;
    }
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##search", Text("Search...", "3E_LE_SEARCH").c_str(), g_search, sizeof(g_search));

    std::vector<int> byCategory[11];
    for (int i = 0; i < static_cast<int>(objects.size()); ++i) {
        const WDBParameterObject& object = objects[i];
        if (LE::IsAdded(object) && LE::IsDeleted(object)) continue;
        const std::string description = LE::DescribeObject(object);
        if (!ContainsNoCase(object.root->GetName(), g_search) && !ContainsNoCase(description.c_str(), g_search)) continue;
        byCategory[CategoryIndex(LE::GetCategory(object))].push_back(i);
    }

    for (int c = 0; c < 11; ++c) {
        if (byCategory[c].empty()) continue;
        const LE::Category category = static_cast<LE::Category>(c);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(CategoryColor(category)));
        const std::string header = CategoryLabel(category) + " (" + std::to_string(byCategory[c].size()) + ")###cat" + std::to_string(c);
        const bool open = ImGui::CollapsingHeader(header.c_str(), c == CategoryIndex(LE::Category::Enemy)
                                                                     || c == CategoryIndex(LE::Category::Generator)
                                                                     ? ImGuiTreeNodeFlags_DefaultOpen : 0);
        ImGui::PopStyleColor();
        if (!open) continue;
        for (int index : byCategory[c]) {
            const WDBParameterObject& object = objects[index];
            const char* mark = LE::IsDeleted(object) ? "x" : (LE::IsAdded(object) ? "+" : (LE::IsChanged(object) ? "*" : " "));
            char line[200];
            std::snprintf(line, sizeof(line), "%s %s  (%s)##o%d", mark, object.root->GetName(), LE::DescribeObject(object).c_str(), index);
            if (ImGui::Selectable(line, IsSelected(object), ImGuiSelectableFlags_AllowDoubleClick)) {
                Select(object);
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) LE::FocusCameraOn(object.root->pos);
            }
        }
    }
    ImGui::EndTabItem();
    ImGui::EndTabBar();
    ImGui::End();
}

// What an attribute means for this kind of object (the ids the game reads).
std::string AttributeName(const WDBParameterObject& object, u32 id) {
    const DBRoot* root = object.root;
    if (LE::IsCharacter(object)) {
        switch (id) {
            case 5: return Text("Model", "3E_LE_A_MODEL");
            case 12: return Text("Look (variant)", "3E_LE_A_VARIANT");
            case 13: return Text("Health", "3E_LE_A_HEALTH");
            case 14: return Text("Zone (boundaries)", "3E_LE_A_ZONE");
            case 17: return Text("Behaviour", "3E_LE_A_BEHAVIOUR");
            case 28: return Text("Drops item", "3E_LE_A_DROP");
            default: break;
        }
    }
    else if (root->type == 6 && root->subType == AITypes::TT_DOOR) {
        switch (id) {
            case 6: return Text("Opening speed", "3E_LE_A_DOORSPEED");
            case 7: return Text("Opening direction", "3E_LE_A_DOORDIR");
            case 8: return Text("Opens when this zone is cleared", "3E_LE_A_DOORZONE");
            case 9: return Text("Opening angle", "3E_LE_A_DOORANGLE");
            case 10: return Text("Leads to", "3E_LE_A_DOORTO");
            default: break;
        }
    }
    else if (root->type == 6 && root->subType == AITypes::TT_ENEMYGENERATOR) {
        switch (id) {
            case 6: return Text("Enemy type", "3E_LE_A_GENTYPE");
            case 10: return Text("Zone it fills", "3E_LE_A_GENZONE");
            case 11: return Text("Entry points", "3E_LE_A_GENPOINTS");
            default: break;
        }
    }
    else if (root->type == 6 && root->subType == AITypes::TT_TRIGGERTHING) {
        if (id == 6) return Text("Switches", "3E_LE_A_TRIGTARGET");
        if (id == 7) return Text("Trigger name", "3E_LE_A_TRIGNAME");
    }
    else if (root->type == 6 && root->subType == AITypes::TT_TELEPORTER && id == 6) {
        return Text("Destination", "3E_LE_A_DEST");
    }
    if (id == 5) return Text("Model", "3E_LE_A_MODEL");
    if (id == 15) return Text("Block", "3E_LE_A_BLOCK");
    return {};
}

void DrawAttributes(const WDBParameterObject& object) {
    DBRoot* root = object.root;
    if (root->attribCount == 0) return;
    if (!ImGui::TreeNodeEx(Label("Attributes", "3E_LE_ATTRS", "3E_LE_Attrs").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) return;
    for (u32 i = 0; i < root->attribCount; ++i) {
        DBAttrib& attrib = root->attribs[i];
        ImGui::PushID(static_cast<int>(i));
        std::string named = AttributeName(object, attrib.id);
        char label[160];
        if (named.empty()) std::snprintf(label, sizeof(label), "#%u", static_cast<unsigned>(attrib.id));
        else std::snprintf(label, sizeof(label), "%s (#%u)", named.c_str(), static_cast<unsigned>(attrib.id));
        if (attrib.type == 0) {
            char buffer[128] = {};
            if (attrib.strValue) std::snprintf(buffer, sizeof(buffer), "%s", attrib.strValue);
            if (ImGui::InputText(label, buffer, sizeof(buffer))) {
                LE::SetAttributeString(root, i, buffer);
                g_respawnPending = true;
                MarkChanged();
            }
        }
        else {
            int value = static_cast<int>(attrib.value);
            if (root->type == 6 && root->subType == AITypes::TT_ENEMYGENERATOR && attrib.id == 6) {
                ImGui::TextDisabled("= %s", CharacterTypeName(attrib.value).c_str());
            }
            if (ImGui::InputInt(label, &value)) {
                attrib.value = static_cast<u32>(value);
                g_respawnPending = true;
                MarkChanged();
            }
        }
        ImGui::PopID();
    }
    ImGui::TreePop();
}

// Characters: whether this one got a character slot and a model, and which
// characters the level has loaded (the game holds a limited number at once).
void DrawCharacterStatus(const WDBParameterObject& object) {
    const DBRoot* root = object.root;
    if (!root || root->type != 6 || std::strcmp(object.kind, "point") != 0) return;
    const u32 subType = root->subType;
    if (subType < 1 || subType > 28 || !g_characterManager || LE::IsDeleted(object)) return;
    std::string names;
    s32 used = 0;
    for (s32 i = 0; i < CHAR_MAX_SLOTS; ++i) {
        const u32 type = g_characterManager->slots[i].thingType;
        if (type == CharSlot::EMPTY_SENTINEL) continue;
        ++used;
        if (!names.empty()) names += ", ";
        names += type <= 28 ? g_charNameTable[type] : "?";
    }
    const Thing* live = LE::FindLiveThing(object);
    if (!g_characterManager->IsCharacterLoaded(subType)) {
        ImGui::TextColored(ImVec4(1, 0.35f, 0.35f, 1), "%s",
                           Format("Character not loaded: no free character slot (%d/%d used).", "3E_LE_CHARNOSLOT", used, CHAR_MAX_SLOTS).c_str());
    }
    else if (live && !live->model) {
        ImGui::TextColored(ImVec4(1, 0.35f, 0.35f, 1), "%s", Text("Character loaded, but its model was not found.", "3E_LE_CHARNOMODEL").c_str());
    }
    ImGui::TextDisabled("%s: %s", g_charNameTable[subType], names.c_str());
}

void DrawProperties(const std::vector<WDBParameterObject>& objects) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x - 350.0f, viewport->Pos.y + 140.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(340.0f, 580.0f), ImGuiCond_FirstUseEver);
    KeepInGameWindow();
    if (!ImGui::Begin(Label("Properties", "3E_LE_PROPS", "3E_LE_Props").c_str())) {
        ImGui::End();
        return;
    }
    const WDBParameterObject* selected = FindSelected(objects);
    if (!selected) {
        ImGui::TextWrapped("%s", Text("Click an object in the level or in the list.", "3E_LE_PICK").c_str());
        ImGui::End();
        return;
    }
    const WDBParameterObject object = *selected;
    DBRoot* root = object.root;
    if (!ImGui::IsAnyItemActive()) LE::Remember(object);

    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(CategoryColor(LE::GetCategory(object))), "%s", LE::DescribeObject(object).c_str());
    ImGui::Text("%s  [%s #%u]", root->GetName(), object.kind, object.ordinal);
    if (LE::IsDeleted(object)) ImGui::TextColored(ImVec4(1, 0.3f, 0.3f, 1), "%s", Text("Deleted (until you undo or revert)", "3E_LE_ISDELETED").c_str());
    else if (LE::IsAdded(object)) ImGui::TextColored(ImVec4(0.3f, 1, 0.3f, 1), "%s", Text("New object (appears after Apply)", "3E_LE_ISADDED").c_str());
    else if (LE::IsChanged(object)) ImGui::TextColored(ImVec4(1, 0.8f, 0.2f, 1), "%s", Text("Changed", "3E_LE_CHANGED").c_str());
    DrawCharacterStatus(object);
    ImGui::Separator();

    int pos[3] = { root->pos.x, root->pos.y, root->pos.z };
    if (ImGui::DragInt3(Label("Position", "3E_LE_POS", "3E_LE_Pos").c_str(), pos, 4.0f)) {
        LE::CommitRemembered();
        LE::MoveObject(object, { pos[0], pos[1], pos[2] });
        MarkChanged();
        g_respawnPending = true;
    }
    if (root->type == 6 && root->subType != 0 && (std::strcmp(object.kind, "point") == 0 || std::strcmp(object.kind, "mesh") == 0)) {
        int degrees = static_cast<int>(std::lround(LE::GetYaw(object) * 360.0 / 65536.0)) % 360;
        if (ImGui::SliderInt(Label("Facing (degrees)", "3E_LE_FACING", "3E_LE_Facing").c_str(), &degrees, 0, 359)) {
            LE::CommitRemembered();
            LE::SetYaw(object, static_cast<s32>(std::lround(degrees * 65536.0 / 360.0)));
            MarkChanged();
            g_respawnPending = true;
        }
        for (int turn = -1; turn <= 1; turn += 2) {
            ImGui::PushID(turn);
            if (ImGui::Button(turn < 0 ? "-90" : "+90")) {
                LE::BeginEdit(object);
                LE::SetYaw(object, LE::GetYaw(object) + turn * 0x4000);
                MarkChanged();
                g_respawnPending = true;
            }
            ImGui::PopID();
            ImGui::SameLine();
        }
        ImGui::NewLine();
    }
    if (LE::CanResize(object) && std::strcmp(object.kind, "sphere") != 0) {
        LVector half;
        LE::GetHalfSize(object, half);
        int size[3] = { half.x * 2, half.y * 2, half.z * 2 };
        if (ImGui::DragInt3(Label("Size", "3E_LE_SIZE", "3E_LE_Size").c_str(), size, 8.0f, 32, 1 << 20)) {
            LE::CommitRemembered();
            LE::SetHalfSize(object, { size[0] / 2, size[1] / 2, size[2] / 2 });
            MarkChanged();
        }
    }
    int fields[3] = { root->field40, root->field44, root->field48 };
    if (ImGui::DragInt3(Label("Rotation / extra", "3E_LE_FIELDS", "3E_LE_Fields").c_str(), fields, 16.0f)) {
        LE::CommitRemembered();
        g_respawnPending = true;
        root->field40 = fields[0];
        root->field44 = fields[1];
        root->field48 = fields[2];
        MarkChanged();
    }
    int type = root->type, subType = root->subType;
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::InputInt(Label("Type", "3E_LE_TYPE", "3E_LE_Type").c_str(), &type)) {
        LE::CommitRemembered();
        g_respawnPending = true;
        root->type = static_cast<u16>(std::clamp(type, 0, 0xFFFF));
        MarkChanged();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::InputInt(Label("Subtype", "3E_LE_SUBTYPE", "3E_LE_Subtype").c_str(), &subType)) {
        LE::CommitRemembered();
        g_respawnPending = true;
        root->subType = static_cast<u16>(std::clamp(subType, 0, 0xFFFF));
        MarkChanged();
    }
    if (std::strcmp(object.kind, "sphere") == 0) {
        DBSphere* sphere = static_cast<DBSphere*>(root);
        if (ImGui::DragInt(Label("Radius", "3E_LE_RADIUS", "3E_LE_Radius").c_str(), &sphere->radius, 4.0f, 0, 1 << 24)) {
            LE::CommitRemembered();
            MarkChanged();
        }
    }
    else if (std::strcmp(object.kind, "volume") == 0 || std::strcmp(object.kind, "block") == 0) {
        DBVolume* volume = static_cast<DBVolume*>(root);
        int lo[3] = { volume->bboxMin.x, volume->bboxMin.y, volume->bboxMin.z };
        int hi[3] = { volume->bboxMax.x, volume->bboxMax.y, volume->bboxMax.z };
        if (ImGui::DragInt3(Label("Bounds min", "3E_LE_BMIN", "3E_LE_BMin").c_str(), lo, 4.0f)) {
            LE::CommitRemembered();
            volume->bboxMin = { lo[0], lo[1], lo[2] };
            MarkChanged();
        }
        if (ImGui::DragInt3(Label("Bounds max", "3E_LE_BMAX", "3E_LE_BMax").c_str(), hi, 4.0f)) {
            LE::CommitRemembered();
            volume->bboxMax = { hi[0], hi[1], hi[2] };
            MarkChanged();
        }
    }
    DrawAttributes(object);
    ImGui::Separator();

    if (ImGui::Button(Label("Focus (F)", "3E_LE_FOCUS", "3E_LE_Focus").c_str())) LE::FocusCameraOn(root->pos);
    ImGui::SameLine();
    ImGui::BeginDisabled(!LE::CanDuplicate(object));
    if (ImGui::Button(Label("Duplicate (Ctrl+D)", "3E_LE_DUP", "3E_LE_Dup").c_str())) g_pendingAction = PendingAction::Duplicate;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!LE::CanDelete(object) || LE::IsDeleted(object));
    if (ImGui::Button(Label("Delete (Del)", "3E_LE_DEL", "3E_LE_Del").c_str())) g_pendingAction = PendingAction::Delete;
    ImGui::EndDisabled();
    if (ImGui::Button(Label("Revert to original", "3E_LE_REVERT", "3E_LE_Revert").c_str())) g_pendingAction = PendingAction::Revert;
    if (Player::s_player) {
        ImGui::SameLine();
        if (ImGui::Button(Label("Move to Jackie", "3E_LE_TOJACKIE", "3E_LE_ToJackie").c_str())) g_pendingAction = PendingAction::ToJackie;
        const LVector jackie = LE::GetJackiePosition();
        ImGui::TextDisabled("Jackie: %d %d %d", jackie.x, jackie.y, jackie.z);
    }
    if (g_respawnPending && !ImGui::IsAnyItemActive()) {
        g_respawnPending = false;
        LE::RespawnLive(object);
    }
    ImGui::End();
}

void DrawAddBar(const std::vector<WDBParameterObject>& objects) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + 320.0f, viewport->Pos.y + viewport->Size.y - 190.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(std::max(400.0f, viewport->Size.x - 680.0f), 180.0f), ImGuiCond_FirstUseEver);
    KeepInGameWindow();
    if (!ImGui::Begin(Label("Add bar", "3E_LE_ADDBAR", "3E_LE_AddBar").c_str())) {
        ImGui::End();
        return;
    }
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("##addsearch", Text("Search...", "3E_LE_SEARCH").c_str(), g_addSearch, sizeof(g_addSearch));
    ImGui::SameLine();
    ImGui::TextDisabled("%s", Text("Click to add in front of the camera, then drag it into place.", "3E_LE_ADDHELP").c_str());

    const ImVec2 buttonSize(150.0f, 0.0f);
    auto flow = [&](int& column) {
        const f32 avail = ImGui::GetContentRegionAvail().x;
        const int perRow = std::max(1, static_cast<int>(avail / (buttonSize.x + ImGui::GetStyle().ItemSpacing.x)));
        if (column % perRow != 0) ImGui::SameLine();
        ++column;
    };

    if (ImGui::BeginTabBar("3E_LE_AddTabs")) {
        if (ImGui::BeginTabItem(Label("Game characters", "3E_LE_CHARS", "3E_LE_CharsTab").c_str())) {
            const std::vector<LE::GlobalTemplate>& templates = LE::GetGlobalTemplates();
            if (templates.empty()) {
                ImGui::TextWrapped("%s", Text("No characters were found in the level files.", "3E_LE_NOCHARS").c_str());
            }
            int column = 0;
            for (size_t i = 0; i < templates.size(); ++i) {
                const LE::GlobalTemplate& tmpl = templates[i];
                if (!ContainsNoCase(tmpl.label.c_str(), g_addSearch)) continue;
                flow(column);
                ImGui::PushID(static_cast<int>(i));
                if (tmpl.likelyBoss) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.45f, 0.15f, 0.45f, 1.0f));
                if (ImGui::Button(tmpl.label.c_str(), buttonSize)) {
                    WDBParameterObject created;
                    if (LE::AddFromTemplate(tmpl, PlacementPoint(), created)) {
                        Select(created);
                        MarkChanged();
                        SetStatus(Text("Added. Drag it into place, then Apply.", "3E_LE_ADDED"), false);
                    }
                }
                if (tmpl.likelyBoss) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", Format("From level file LEV%02u%s", "3E_LE_FROMLEVEL", static_cast<unsigned>(tmpl.levelFile),
                                                   tmpl.likelyBoss ? Text(" (boss: may need its own arena)", "3E_LE_BOSSTIP").c_str() : "").c_str());
                }
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(Label("This level's objects", "3E_LE_LEVELOBJS", "3E_LE_LevelTab").c_str())) {
            std::map<std::string, int> firstIndex;
            for (int i = 0; i < static_cast<int>(objects.size()); ++i) {
                const WDBParameterObject& object = objects[i];
                if (!LE::CanDuplicate(object) || LE::IsDeleted(object)) continue;
                const LE::Category category = LE::GetCategory(object);
                if (category == LE::Category::Player || category == LE::Category::Point || category == LE::Category::Other) continue;
                const std::string key = CategoryLabel(category) + ": " + LE::DescribeObject(object);
                if (!firstIndex.count(key)) firstIndex[key] = i;
            }
            int column = 0;
            for (const auto& [key, index] : firstIndex) {
                if (!ContainsNoCase(key.c_str(), g_addSearch)) continue;
                flow(column);
                ImGui::PushID(index);
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(CategoryColor(LE::GetCategory(objects[index]))));
                const bool clicked = ImGui::Button(key.c_str(), buttonSize);
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", key.c_str());
                if (clicked) {
                    Select(objects[index]);
                    if (DuplicateSelected(objects, true)) SetStatus(Text("Added. Drag it into place, then Apply.", "3E_LE_ADDED"), false);
                }
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void DrawHelp() {
    if (!g_showHelp) return;
    ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_FirstUseEver);
    KeepInGameWindow();
    if (ImGui::Begin(Label("Shortcuts", "3E_LE_HELPWIN", "3E_LE_HelpWin").c_str(), &g_showHelp, ImGuiWindowFlags_AlwaysAutoResize)) {
        static const char* const rows[][3] = {
            { "Right mouse + move", "3E_LE_K_LOOK", "look around" },
            { "Right mouse + W A S D / Q E", "3E_LE_K_FLY", "fly (Shift: faster, wheel: speed)" },
            { "Mouse wheel / middle mouse", "3E_LE_K_WHEEL", "move forward / pan" },
            { "Left click", "3E_LE_K_PICK", "select a model or icon" },
            { "Drag the arrows / yellow square", "3E_LE_K_DRAG", "move on X Y Z / on the ground" },
            { "Arrows, Page Up / Down", "3E_LE_K_NUDGE", "nudge the selection" },
            { "W / E / R", "3E_LE_K_TOOLS", "move / rotate / resize tool" },
            { "Space", "3E_LE_K_FREEZE", "freeze or run the level" },
            { "Delete, Ctrl+D, Ctrl+Z, Ctrl+Y", "3E_LE_K_EDIT", "delete, duplicate, undo, redo" },
            { "F, Esc", "3E_LE_K_FOCUS", "focus, deselect" },
            { "Tab", "3E_LE_K_TAB", "switch editor camera / play as Jackie" },
            { "Ctrl+S, F5", "3E_LE_K_SAVE", "save to this level, apply (save + reload)" },
        };
        if (ImGui::BeginTable("keys", 2, ImGuiTableFlags_RowBg)) {
            for (const auto& row : rows) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row[0]);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(Text(row[2], row[1]).c_str());
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}

void RequestLoad(int choiceIndex) {
    World* world = g_game ? g_game->GetWorld() : nullptr;
    const GameState state = g_game ? g_game->GetState() : GameState::PrePlay;
    if (!world || (state != GameState::PrePlay && state != GameState::Play)) {
        SetStatus(Text("Start a game first, then load a level from here.", "3E_LE_NEEDGAME"), true);
        g_pendingNewLevel = false;
        return;
    }
    const LevelChoice& choice = kLevels[choiceIndex];
    const s32 levelIndex = world->LevelIDToIndex(choice.levelID);
    if (levelIndex < 0) {
        SetStatus(Text("This level is not available.", "3E_LE_NOLEVEL"), true);
        g_pendingNewLevel = false;
        return;
    }
    const s32 petalCount = world->GetLevelPetalCountFromIndex(static_cast<u32>(levelIndex));
    const u32 petal = (choice.petalIndex < petalCount) ? static_cast<u32>(choice.petalIndex) : 0u;
    world->SetTargetLevelPetal(static_cast<u32>(levelIndex), petal);
    world->ResetLevel();
    g_game->SetState(GameState::QueueLevelPetalLoad);
    g_hasSelection = false;
    SetStatus(Text("Loading level...", "3E_LE_LOADING"), false);
}

void DrawLevelPicker() {
    const int levelCount = static_cast<int>(sizeof(kLevels) / sizeof(kLevels[0]));
    g_levelChoice = std::clamp(g_levelChoice, 0, levelCount - 1);
    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::BeginCombo(Label("Level", "3E_LE_LEVEL", "3E_LE_LevelCombo").c_str(), kLevels[g_levelChoice].label)) {
        for (int i = 0; i < levelCount; ++i) {
            if (ImGui::Selectable(kLevels[i].label, i == g_levelChoice)) g_levelChoice = i;
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button(Label("Load", "3E_LE_LOAD", "3E_LE_LoadBtn").c_str())) RequestLoad(g_levelChoice);
}

bool ChoiceIsLoaded(int choiceIndex) {
    const LevelChoice& choice = kLevels[choiceIndex];
    return LE::HasCapture() && LE::CapturedLevelID() == choice.levelID
        && static_cast<s32>(LE::CapturedPetalIndex()) == choice.petalIndex;
}

void RunPendingNewLevel() {
    if (!g_pendingNewLevel || !LE::IsEditorModeActive() || !ChoiceIsLoaded(g_pendingChoice)) return;
    g_pendingNewLevel = false;
    std::string message;
    if (LE::BuildEmptyLevel(g_newLevelName, message)) {
        SetProjectName(g_newLevelName);
        g_dirty = false;
        g_hasSelection = false;
        SetStatus(Format("New level \"%s\" created (%s objects removed). Add characters and objects from the add bar, then Apply.",
                         "3E_LE_NEWDONE", g_newLevelName, message.c_str()), false);
    }
    else SetStatus(message, true);
}

void DrawNewLevel() {
    ImGui::SeparatorText(Text("New level", "3E_LE_NEWLEVEL").c_str());
    ImGui::TextWrapped("%s", Text("Starts an empty level on the chosen map: enemies, bosses, generators and items are removed "
                                  "(Jackie, doors and zones stay). It is saved as its own mod with this name; fill it from the add bar.",
                                  "3E_LE_NEWHELP").c_str());
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputText(Label("Level name", "3E_LE_NEWNAME", "3E_LE_NewName").c_str(), g_newLevelName, sizeof(g_newLevelName));
    ImGui::TextDisabled("%s", Format("Map: %s", "3E_LE_NEWMAP", kLevels[g_levelChoice].label).c_str());
    if (ImGui::Button(Label("Create new empty level", "3E_LE_NEWBTN", "3E_LE_NewBtn").c_str(), ImVec2(260.0f, 30.0f))) {
        if (!LE::IsValidModName(g_newLevelName)) {
            SetStatus(Text("Invalid level name (letters, numbers, - and _ only).", "3E_LE_BADNAME"), true);
        }
        else {
            g_pendingNewLevel = true;
            g_pendingChoice = g_levelChoice;
            LE::SetEditorOpen(true);
            if (!ChoiceIsLoaded(g_levelChoice)) RequestLoad(g_levelChoice);
        }
    }
}

// ---------------------------------------------------------------- mods manager

std::string ModsDir() {
    return std::string(apppaths::kModsDir);
}

// Level parts a mod changes: levels/levXX/parameters_petalNN.json
std::vector<std::pair<int, int>> ModLevelParts(const std::string& folder) {
    std::vector<std::pair<int, int>> parts;
    std::error_code ec;
    const std::filesystem::path levels = std::filesystem::path(ModsDir()) / folder / "levels";
    if (!std::filesystem::is_directory(levels, ec)) return parts;
    for (const auto& dir : std::filesystem::directory_iterator(levels, ec)) {
        int level = -1;
        if (std::sscanf(dir.path().filename().string().c_str(), "lev%d", &level) != 1) continue;
        for (const auto& file : std::filesystem::directory_iterator(dir.path(), ec)) {
            int petal = -1;
            if (std::sscanf(file.path().filename().string().c_str(), "parameters_petal%d.json", &petal) == 1) {
                parts.emplace_back(level, petal);
            }
        }
    }
    std::sort(parts.begin(), parts.end());
    return parts;
}

int ChoiceFor(int levelID, int petal) {
    for (int i = 0; i < static_cast<int>(sizeof(kLevels) / sizeof(kLevels[0])); ++i) {
        if (kLevels[i].levelID == levelID && kLevels[i].petalIndex == petal) return i;
    }
    return -1;
}

void ReloadMods() {
#ifdef MOD_LOADER
    ModLoader::Instance().Reload();
#endif
}

void OpenFolder(const std::string& path) {
#ifdef _WIN32
    std::error_code ec;
    const std::string full = std::filesystem::absolute(std::filesystem::path(path), ec).string();
    ShellExecuteA(nullptr, "open", full.c_str(), nullptr, nullptr, 1 /* SW_SHOWNORMAL */);
#else
    (void)path;
#endif
}

void DrawProjects() {
    ImGui::SeparatorText(Text("Editing folder (projects)", "3E_LE_PROJECTS").c_str());
    ImGui::TextWrapped("%s", Text("Saves go to ~editor/<project>. The game shows them only while the editor is open. "
                                  "Export to mods when you are done; anything not exported does not show in normal play.",
                                  "3E_LE_PROJHELP").c_str());
    static std::string deleteProject;
    for (const std::string& name : LE::ListProjects()) {
        ImGui::PushID(name.c_str());
        const bool current = name == g_modName;
        if (current) ImGui::TextColored(ImVec4(0.5f, 1.0f, 0.5f, 1.0f), "%s  *", name.c_str());
        else ImGui::TextUnformatted(name.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(Label("Edit", "3E_LE_MODEDIT", "3E_LE_ProjEdit").c_str())) {
            SetProjectName(name.c_str());
            SetStatus(Format("Editing project \"%s\". Reload the level to see its saved changes.", "3E_LE_PROJEDITING", name.c_str()), false);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(Label("Export to mods", "3E_LE_EXPORT", "3E_LE_ProjExport").c_str())) {
            std::string message;
            if (LE::ExportProject(name, message))
                SetStatus(Format("Exported to %s. It now shows in normal play (Options > Mods).", "3E_LE_EXPORTED", message.c_str()), false);
            else SetStatus(message, true);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(Label("Folder", "3E_LE_MODFOLDER", "3E_LE_ProjFolder").c_str())) OpenFolder("~editor/" + name);
        ImGui::SameLine();
        if (ImGui::SmallButton(Label("Delete", "3E_LE_MODDELETE", "3E_LE_ProjDelete").c_str())) {
            deleteProject = name;
            ImGui::OpenPopup("3E_LE_DeleteProject");
        }
        if (ImGui::BeginPopup("3E_LE_DeleteProject")) {
            ImGui::TextUnformatted(Format("Delete the project \"%s\" from the editing folder? Exported mods are not touched.",
                                          "3E_LE_PROJDELETEQ", deleteProject.c_str()).c_str());
            if (ImGui::Button(Label("Yes, delete", "3E_LE_MODDELETEYES", "3E_LE_ProjDeleteYes").c_str())) {
                std::error_code ec;
                std::filesystem::remove_all(std::filesystem::path("~editor") / deleteProject, ec);
                SetStatus(ec ? ec.message() : Text("Project deleted.", "3E_LE_PROJDELETED"), ec.operator bool());
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(Label("Cancel", "3E_LE_CANCEL", "3E_LE_Cancel").c_str())) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
}

void DrawModsManager() {
    DrawProjects();
    ImGui::SeparatorText(Text("Mods", "3E_LE_MODS").c_str());
    ImGui::TextWrapped("%s", Text("Exported mods in ~mods (what normal play uses). Tick to enable; Edit copies a mod into the "
                                  "editing folder to change it; click a level to edit it.", "3E_LE_MODSHELP").c_str());
#ifdef MOD_LOADER
    const std::vector<ModInfo> mods = ModLoader::Instance().GetMods();
    if (mods.empty()) ImGui::TextDisabled("%s", Text("No mods yet.", "3E_LE_NOMODS").c_str());
    for (const ModInfo& mod : mods) {
        ImGui::PushID(mod.folder.c_str());
        bool enabled = mod.enabled;
        if (ImGui::Checkbox("##on", &enabled)) {
            ModLoader::Instance().SetModEnabled(mod.folder, enabled);
            ReloadMods();
        }
        ImGui::SameLine();
        const bool editing = mod.folder == g_modName;
        if (editing) ImGui::TextColored(ImVec4(0.5f, 1.0f, 0.5f, 1.0f), "%s  *", mod.folder.c_str());
        else ImGui::TextUnformatted(mod.folder.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(Label("Edit", "3E_LE_MODEDIT", "3E_LE_ModEdit").c_str())) {
            std::string message;
            LE::OpenModInProject(mod.folder, message);
            SetProjectName(mod.folder.c_str());
            SetStatus(Format("Editing project \"%s\" (copied from the mod). Save, then Export to update the mod.", "3E_LE_MODEDITING", mod.folder.c_str()), false);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(Label("Folder", "3E_LE_MODFOLDER", "3E_LE_ModFolder").c_str())) OpenFolder(ModsDir() + "/" + mod.folder);
        ImGui::SameLine();
        if (ImGui::SmallButton(Label("Delete", "3E_LE_MODDELETE", "3E_LE_ModDelete").c_str())) {
            g_deleteModFolder = mod.folder;
            ImGui::OpenPopup("3E_LE_DeleteMod");
        }
        if (ImGui::BeginPopup("3E_LE_DeleteMod")) {
            ImGui::TextUnformatted(Format("Delete the mod \"%s\" and all its files?", "3E_LE_MODDELETEQ", g_deleteModFolder.c_str()).c_str());
            if (ImGui::Button(Label("Yes, delete", "3E_LE_MODDELETEYES", "3E_LE_ModDeleteYes").c_str())) {
                std::error_code ec;
                std::filesystem::remove_all(std::filesystem::path(ModsDir()) / g_deleteModFolder, ec);
                ReloadMods();
                SetStatus(ec ? ec.message() : Text("Mod deleted. Reload the level to see the original.", "3E_LE_MODDELETED"), ec.operator bool());
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(Label("Cancel", "3E_LE_CANCEL", "3E_LE_Cancel").c_str())) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        const std::vector<std::pair<int, int>> parts = ModLevelParts(mod.folder);
        if (!parts.empty()) {
            ImGui::Indent();
            for (const auto& [level, petal] : parts) {
                const int choice = ChoiceFor(level, petal);
                ImGui::PushID(level * 100 + petal);
                const std::string label = choice >= 0 ? std::string(kLevels[choice].label)
                                                      : ("lev" + std::to_string(level) + " / " + std::to_string(petal + 1));
                if (ImGui::SmallButton(label.c_str()) && choice >= 0) {
                    g_levelChoice = choice;
                    std::string message;
                    LE::OpenModInProject(mod.folder, message);
                    SetProjectName(mod.folder.c_str());
                    LE::SetEditorOpen(true);
                    RequestLoad(choice);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Text("Load this level and edit it in this mod", "3E_LE_MODLOADTIP").c_str());
                ImGui::SameLine();
                ImGui::PopID();
            }
            ImGui::NewLine();
            ImGui::Unindent();
        }
        ImGui::PopID();
    }

    ImGui::SetNextItemWidth(160.0f);
    ImGui::InputText("##newmod", g_newModName, sizeof(g_newModName));
    ImGui::SameLine();
    if (ImGui::Button(Label("New project", "3E_LE_PROJNEW", "3E_LE_ProjNew").c_str())) {
        if (!LE::IsValidModName(g_newModName)) {
            SetStatus(Text("Invalid level name (letters, numbers, - and _ only).", "3E_LE_BADNAME"), true);
        }
        else {
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::path("~editor") / g_newModName, ec);
            SetProjectName(g_newModName);
            SetStatus(Format("New project \"%s\". Save your edits, then Export to mods.", "3E_LE_PROJNEWDONE", g_newModName), false);
        }
    }

    ImGui::SetNextItemWidth(260.0f);
    ImGui::InputTextWithHint("##import", Text("Folder of a mod to import", "3E_LE_IMPORTHINT").c_str(), g_importPath, sizeof(g_importPath));
    ImGui::SameLine();
    if (ImGui::Button(Label("Import", "3E_LE_IMPORT", "3E_LE_Import").c_str())) {
        std::error_code ec;
        std::filesystem::path source(std::filesystem::u8path(g_importPath));
        while (!source.empty() && !source.has_filename()) source = source.parent_path();
        if (!std::filesystem::is_directory(source, ec)) {
            SetStatus(Text("That folder was not found. Paste the full path of the mod folder.", "3E_LE_IMPORTBAD"), true);
        }
        else {
            const std::filesystem::path target = std::filesystem::path(ModsDir()) / source.filename();
            std::filesystem::copy(source, target, std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
            ReloadMods();
            if (ec) SetStatus(ec.message(), true);
            else SetStatus(Format("Imported the mod \"%s\".", "3E_LE_IMPORTED", source.filename().string().c_str()), false);
        }
    }
    if (ImGui::Button(Label("Open mods folder", "3E_LE_OPENMODS", "3E_LE_OpenMods").c_str())) OpenFolder(ModsDir());
#else
    ImGui::TextDisabled("Mod loader is not built in.");
#endif
}

} // namespace

namespace ThreeChanLevelEditorUI {

bool IsWindowOpen() {
    return g_windowOpen;
}

void SetWindowOpen(bool open) {
    g_windowOpen = open;
}

void DrawTab() {
    ImGui::TextWrapped("%s", Text("Visual level editor: fly around the level, click objects, drag them with the arrows, "
                                  "delete or add objects, then Apply. Changes are saved as a mod; the game files are never changed.",
                                  "3E_LE_INTRO").c_str());
    ImGui::Separator();
    DrawLevelPicker();

    const bool open = LE::IsEditorOpen();
    if (ImGui::Button(open ? Label("Close visual editor", "3E_LE_CLOSE", "3E_LE_OpenBtn").c_str()
                           : Label("Open visual editor", "3E_LE_OPEN", "3E_LE_OpenBtn").c_str(),
                      ImVec2(260.0f, 36.0f))) {
        if (open) RequestExit();
        else LE::SetEditorOpen(true);
    }
    if (!LE::HasCapture()) {
        ImGui::TextDisabled("%s", Text("Load a level to start editing.", "3E_LE_START").c_str());
    }
    DrawNewLevel();
    ImGui::Separator();
    ImGui::TextWrapped("%s", Text("Sample level: keeps this map and adds a ring of different characters from the whole game "
                                  "and extra items around Jackie's start, saved as the mod 3EChanArena.", "3E_LE_ARENAHELP").c_str());
    ImGui::BeginDisabled(!LE::HasCapture());
    if (ImGui::Button(Label("Create sample level", "3E_LE_ARENA", "3E_LE_ArenaBtn").c_str(), ImVec2(260.0f, 30.0f))) {
        std::string message;
        if (LE::BuildSampleLevel(message)) SetStatus(Text("Sample level created and saved as the mod 3EChanArena.", "3E_LE_ARENADONE"), false);
        else SetStatus(message, true);
    }
    ImGui::EndDisabled();
    if (!g_status.empty()) {
        ImGui::TextColored(g_statusIsError ? ImVec4(1.0f, 0.4f, 0.4f, 1.0f) : ImVec4(0.5f, 1.0f, 0.5f, 1.0f), "%s",
                           g_status.c_str());
    }
    DrawModsManager();
}

void DrawEditor() {
    // Editing session: the project's saved files show only while the editor is
    // open. When it closes, reload so the level is back to what mods give.
    {
        static bool wasSession = false;
        const bool session = g_windowOpen || LE::IsEditorOpen();
        LE::SetEditingSession(session);
        if (!ImGui::IsAnyItemActive() && LE::GetProject() != g_modName) {
            std::snprintf(g_modName, sizeof(g_modName), "%s", LE::GetProject().c_str());
        }
        if (wasSession && !session && LE::HasCapture() && g_game && g_game->GetState() == GameState::Play) {
            LE::ReloadCurrentPetal();
        }
        wasSession = session;
        // Entering a level can leave the editor with a stale copy of it: reload
        // once so what you see is what you edit.
        static int staleReloads = 0;
        static s32 staleLevel = -1;
        static u32 staleFrames = 0;
        if (session && LE::CaptureIsStale()) {
            const s32 level = g_game->GetWorld()->GetCurLevelID();
            if (level != staleLevel) { staleLevel = level; staleReloads = 0; }
            if (++staleFrames > 30 && staleReloads < 2) {
                staleFrames = 0;
                ++staleReloads;
                g_hasSelection = false;
                LE::ReloadCurrentPetal();
                SetStatus(Text("Loading level...", "3E_LE_LOADING"), false);
            }
        }
        else staleFrames = 0;
    }
    RunPendingNewLevel();
    if (g_exitRequested) {
        ImGui::OpenPopup(Label("Level Editor", "3E_LE_TITLE", "3E_LE_ExitPopup").c_str());
        g_exitRequested = false;
    }
    if (ImGui::BeginPopupModal(Label("Level Editor", "3E_LE_TITLE", "3E_LE_ExitPopup").c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(Text("You have edits that are not saved. Save them before leaving?", "3E_LE_EXITQ").c_str());
        if (ImGui::Button(Label("Save and apply", "3E_LE_EXITSAVE", "3E_LE_ExitSave").c_str())) {
            Save(true);
            LE::SetEditorOpen(false);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(Label("Leave without saving", "3E_LE_EXITDISCARD", "3E_LE_ExitDiscard").c_str())) {
            g_dirty = false;
            LE::ReloadCurrentPetal();
            LE::SetEditorOpen(false);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(Label("Cancel", "3E_LE_CANCEL", "3E_LE_Cancel").c_str())) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (g_windowOpen) {
        ImGui::SetNextWindowSize(ImVec2(460.0f, 0.0f), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(Label("Level Editor", "3E_LE_TAB", "3E_LE_MainWindow").c_str(), &g_windowOpen)) DrawTab();
        ImGui::End();
    }
    if (!LE::IsEditorOpen()) {
        LE::SetShownBlocks({});
        return;
    }

    if (!LE::IsEditorModeActive()) {
        // Waiting for a level in Play state (loading, menu, cutscene...).
        g_drag = DragMode::None;
        ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(Label("Level Editor", "3E_LE_TAB", "3E_LE_Toolbar").c_str())) {
            ImGui::TextWrapped("%s", Text("The editor starts when a level is being played. Load a level:", "3E_LE_WAIT").c_str());
            DrawLevelPicker();
            if (ImGui::Button(Label("Exit editor", "3E_LE_EXIT", "3E_LE_Exit").c_str())) RequestExit();
            if (!g_status.empty()) ImGui::TextUnformatted(g_status.c_str());
        }
        ImGui::End();
        return;
    }

    // Keyboard goes to the level while the mouse is over it (not to a window).
    ImGuiIO& io = ImGui::GetIO();
    if (!io.WantCaptureMouse && !io.WantTextInput && !ImGui::IsAnyItemActive() && io.WantCaptureKeyboard
        && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
        ImGui::SetWindowFocus(nullptr);
    }

    const std::vector<WDBParameterObject> objects = LE::CollectLiveObjects();
    g_links = LE::BuildScenarioLinks(objects);
    UpdateScenes(objects);
    ApplySceneFilter();
    UpdateCameraInput();
    DrawViewport(objects);
    HandleShortcuts(objects);
    RunPendingAction(objects);
    DrawToolbar(objects);
    DrawOutliner(objects);
    DrawProperties(objects);
    DrawAddBar(objects);
    DrawScenario(objects);
    DrawHelp();
}

}
