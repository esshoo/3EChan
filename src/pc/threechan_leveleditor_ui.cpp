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

enum class DragMode { None, AxisX, AxisY, AxisZ, PlaneXZ, Look };
DragMode g_drag = DragMode::None;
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

void DrawViewport(const std::vector<WDBParameterObject>& objects) {
    ImDrawList* draw = ImGui::GetBackgroundDrawList(ImGui::GetMainViewport());
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const LE::EditorCamera& cam = LE::GetEditorCamera();

    struct Shape {
        int index;
        bool model;
        bool zone;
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

        Shape shape{};
        shape.index = i;
        shape.zone = std::strcmp(object.kind, "volume") == 0;
        shape.model = LE::GetObjectCorners(object, shape.corners, shape.anchor);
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

    // Gizmo on the selected model (fixed size on screen).
    ImVec2 center;
    GizmoAxis axes[3];
    const bool gizmo = selected && !LE::IsDeleted(*selected) && !LE::IsPlayMode() && BuildGizmo(selectedAnchor, center, axes);
    static const ImU32 axisColors[3] = { IM_COL32(255, 60, 60, 255), IM_COL32(60, 255, 60, 255), IM_COL32(60, 120, 255, 255) };
    int hoveredAxis = -1;
    if (gizmo) {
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

    // Mouse: start a gizmo drag, or pick an object.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse && g_drag == DragMode::None) {
        if (gizmo && hoveredAxis >= 0) {
            g_drag = hoveredAxis == 3 ? DragMode::PlaneXZ : static_cast<DragMode>(static_cast<int>(DragMode::AxisX) + hoveredAxis);
            g_dragMouseStart = mouse;
            g_dragStartPos = selected->root->pos;
            for (int a = 0; a < 3; ++a) g_dragAxisScreen[a] = axes[a].valid ? axes[a].perUnit : ImVec2(0.0f, 0.0f);
            LE::BeginEdit(*selected);
        }
        else if (hovered >= 0) {
            Select(objects[hovered]);
        }
        else {
            g_hasSelection = false;
        }
    }

    // Mouse: continue a gizmo drag (moves the object's position in the level).
    if (selected && g_drag != DragMode::None && g_drag != DragMode::Look) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            g_drag = DragMode::None;
            MarkChanged();
            LE::RespawnLive(*selected); // rebuild the model where it was dropped
        }
        else {
            const ImVec2 d(mouse.x - g_dragMouseStart.x, mouse.y - g_dragMouseStart.y);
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

void RotateSelected(const std::vector<WDBParameterObject>& objects, s32 amount) {
    const WDBParameterObject* selected = FindSelected(objects);
    if (!selected || LE::IsDeleted(*selected)) return;
    LE::BeginEdit(*selected);
    selected->root->field44 = (selected->root->field44 + amount) & 0xFFFF;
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
    if (!ctrl && ImGui::IsKeyPressed(ImGuiKey_R, false)) RotateSelected(objects, io.KeyShift ? -0x4000 : 0x4000);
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

void DrawToolbar(const std::vector<WDBParameterObject>& objects) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x * 0.5f, viewport->Pos.y + 24.0f), ImGuiCond_FirstUseEver,
                            ImVec2(0.5f, 0.0f));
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
    if (ImGui::Button(Label("Save", "3E_LE_SAVE", "3E_LE_Save").c_str())) Save(false);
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
                                       "Del | Ctrl+D | Ctrl+Z | R rotate | F focus | Tab play | F1 all shortcuts",
                                       "3E_LE_HELP").c_str());
    }
    if (!g_status.empty()) {
        ImGui::TextColored(g_statusIsError ? ImVec4(1.0f, 0.4f, 0.4f, 1.0f) : ImVec4(0.5f, 1.0f, 0.5f, 1.0f), "%s",
                           g_status.c_str());
    }
    ImGui::End();
}

void DrawOutliner(const std::vector<WDBParameterObject>& objects) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + 10.0f, viewport->Pos.y + 140.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(300.0f, 460.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(Label("Objects", "3E_LE_OUTLINER", "3E_LE_Outliner").c_str())) {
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
    ImGui::End();
}

void DrawAttributes(const WDBParameterObject& object) {
    DBRoot* root = object.root;
    if (root->attribCount == 0) return;
    if (!ImGui::TreeNodeEx(Label("Attributes", "3E_LE_ATTRS", "3E_LE_Attrs").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) return;
    for (u32 i = 0; i < root->attribCount; ++i) {
        DBAttrib& attrib = root->attribs[i];
        ImGui::PushID(static_cast<int>(i));
        char label[32];
        std::snprintf(label, sizeof(label), "#%u", static_cast<unsigned>(attrib.id));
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
    if (ImGui::Begin(Label("Shortcuts", "3E_LE_HELPWIN", "3E_LE_HelpWin").c_str(), &g_showHelp, ImGuiWindowFlags_AlwaysAutoResize)) {
        static const char* const rows[][3] = {
            { "Right mouse + move", "3E_LE_K_LOOK", "look around" },
            { "Right mouse + W A S D / Q E", "3E_LE_K_FLY", "fly (Shift: faster, wheel: speed)" },
            { "Mouse wheel / middle mouse", "3E_LE_K_WHEEL", "move forward / pan" },
            { "Left click", "3E_LE_K_PICK", "select a model or icon" },
            { "Drag the arrows / yellow square", "3E_LE_K_DRAG", "move on X Y Z / on the ground" },
            { "Arrows, Page Up / Down", "3E_LE_K_NUDGE", "nudge the selection" },
            { "R / Shift+R", "3E_LE_K_ROT", "rotate 90 degrees" },
            { "Delete, Ctrl+D, Ctrl+Z, Ctrl+Y", "3E_LE_K_EDIT", "delete, duplicate, undo, redo" },
            { "F, Esc", "3E_LE_K_FOCUS", "focus, deselect" },
            { "Tab", "3E_LE_K_TAB", "switch editor camera / play as Jackie" },
            { "Ctrl+S, F5", "3E_LE_K_SAVE", "save, apply (save + reload)" },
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
    if (!LE::IsEditorOpen()) return;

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
    UpdateCameraInput();
    DrawViewport(objects);
    HandleShortcuts(objects);
    RunPendingAction(objects);
    DrawToolbar(objects);
    DrawOutliner(objects);
    DrawProperties(objects);
    DrawAddBar(objects);
    DrawHelp();
}

}
