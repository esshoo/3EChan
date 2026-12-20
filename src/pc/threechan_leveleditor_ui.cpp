#include "pc/threechan_leveleditor_ui.h"
#include "pc/imgui_localization.h"

#include "ai/player.h"
#include "ai/thing.h"
#include "extra/threechan_leveleditor.h"
#include "gen/camera.h"
#include "gen/database.h"
#include "gen/display.h"
#include "gen/game.h"
#include "gen/world.h"
#include "imgui.h"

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

void MarkChanged() {
    g_changedRefreshFrames = 0;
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

bool Project(const LVector& point, ImVec2& out) {
    Camera* camera = GameCamera();
    if (!camera) return false;
    f32 sx = 0.0f, sy = 0.0f;
    if (!camera->WorldToScreen(point, &sx, &sy)) return false;
    const ChanProjectionState port = g_display->GetChanProjectionState();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const f32 scaleX = port.width > 0 ? viewport->Size.x / static_cast<f32>(port.width) : 1.0f;
    const f32 scaleY = port.height > 0 ? viewport->Size.y / static_cast<f32>(port.height) : 1.0f;
    out = ImVec2(viewport->Pos.x + sx * scaleX, viewport->Pos.y + sy * scaleY);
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

void DrawBox(ImDrawList* draw, const LVector& lo, const LVector& hi, ImU32 color, f32 thickness) {
    const LVector corners[8] = {
        { lo.x, lo.y, lo.z }, { hi.x, lo.y, lo.z }, { hi.x, lo.y, hi.z }, { lo.x, lo.y, hi.z },
        { lo.x, hi.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z },
    };
    ImVec2 screen[8];
    bool visible[8];
    for (int i = 0; i < 8; ++i) visible[i] = Project(corners[i], screen[i]);
    static const int edges[12][2] = { { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 }, { 4, 5 }, { 5, 6 },
                                      { 6, 7 }, { 7, 4 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
    for (const auto& edge : edges) {
        if (visible[edge[0]] && visible[edge[1]]) draw->AddLine(screen[edge[0]], screen[edge[1]], color, thickness);
    }
}

// Screen rectangle covered by a world box; false when part of it is behind the camera.
bool ProjectBox(const LVector& lo, const LVector& hi, ImVec2& outMin, ImVec2& outMax) {
    outMin = ImVec2(1e9f, 1e9f);
    outMax = ImVec2(-1e9f, -1e9f);
    for (int i = 0; i < 8; ++i) {
        const LVector c = { (i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z };
        ImVec2 sp;
        if (!Project(c, sp)) return false;
        outMin.x = std::min(outMin.x, sp.x);
        outMin.y = std::min(outMin.y, sp.y);
        outMax.x = std::max(outMax.x, sp.x);
        outMax.y = std::max(outMax.y, sp.y);
    }
    return true;
}

void DrawLabel(ImDrawList* draw, const ImVec2& at, const std::string& text) {
    draw->AddText(ImVec2(at.x + 1, at.y + 1), IM_COL32(0, 0, 0, 255), text.c_str());
    draw->AddText(at, IM_COL32(255, 255, 255, 255), text.c_str());
}

// Gizmo axis end points; returns false when the object is off screen.
bool GizmoAxes(const LVector& pos, ImVec2& center, ImVec2 ends[3], f32& worldLength) {
    if (!Project(pos, center)) return false;
    const LE::EditorCamera& cam = LE::GetEditorCamera();
    const f32 dx = cam.x - pos.x, dy = cam.y - pos.y, dz = cam.z - pos.z;
    worldLength = std::max(60.0f, std::sqrt(dx * dx + dy * dy + dz * dz) * 0.12f);
    const LVector tips[3] = { Offset(pos, worldLength, 0.0f, 0.0f), Offset(pos, 0.0f, cam.upSign * worldLength, 0.0f),
                              Offset(pos, 0.0f, 0.0f, worldLength) };
    for (int i = 0; i < 3; ++i) {
        if (!Project(tips[i], ends[i])) ends[i] = center;
    }
    return true;
}

void DrawViewport(const std::vector<WDBParameterObject>& objects) {
    ImDrawList* draw = ImGui::GetBackgroundDrawList(ImGui::GetMainViewport());
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;

    struct Shape {
        int index;
        bool model;
        LVector lo, hi;
        ImVec2 smin, smax;
        bool onScreen;
        ImVec2 icon;
        bool iconOnScreen;
    };
    std::vector<Shape> shapes;
    shapes.reserve(objects.size());

    // Hovered object: an icon under the mouse wins, else the smallest model box.
    int hovered = -1;
    f32 bestIcon = 10.0f;
    f32 bestArea = 1e18f;
    bool hoveredByIcon = false;

    for (int i = 0; i < static_cast<int>(objects.size()); ++i) {
        const WDBParameterObject& object = objects[i];
        const LE::Category category = LE::GetCategory(object);
        const bool selected = IsSelected(object);
        if (!selected && !g_categoryVisible[CategoryIndex(category)]) continue;
        if (LE::IsDeleted(object) && LE::IsAdded(object) && !selected) continue;

        Shape shape{};
        shape.index = i;
        shape.model = LE::GetObjectBounds(object, shape.lo, shape.hi);
        shape.onScreen = ProjectBox(shape.lo, shape.hi, shape.smin, shape.smax);
        shape.iconOnScreen = Project(object.root->pos, shape.icon);
        shapes.push_back(shape);

        const bool zone = std::strcmp(object.kind, "volume") == 0;
        if (shape.model && shape.onScreen && !zone) {
            if (mouse.x >= shape.smin.x && mouse.x <= shape.smax.x && mouse.y >= shape.smin.y && mouse.y <= shape.smax.y) {
                const f32 area = (shape.smax.x - shape.smin.x) * (shape.smax.y - shape.smin.y);
                if (!hoveredByIcon && area < bestArea) {
                    bestArea = area;
                    hovered = i;
                }
            }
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

    for (const Shape& shape : shapes) {
        const WDBParameterObject& object = objects[shape.index];
        const LE::Category category = LE::GetCategory(object);
        const bool selected = IsSelected(object);
        const bool isHovered = shape.index == hovered;
        const ImU32 color = CategoryColor(category);
        const bool zone = std::strcmp(object.kind, "volume") == 0;

        if (zone) {
            if (g_showZones || selected || isHovered) {
                const ImU32 zoneColor = selected ? IM_COL32(255, 255, 255, 230) : (isHovered ? color : (color & 0x50FFFFFFu));
                DrawBox(draw, shape.lo, shape.hi, zoneColor, selected ? 2.0f : 1.0f);
            }
        }
        else if (shape.model && (selected || isHovered || LE::IsAdded(object) || LE::IsDeleted(object))) {
            ImU32 boxColor = isHovered ? color : IM_COL32(255, 255, 255, 255);
            if (!selected && !isHovered) boxColor = LE::IsDeleted(object) ? IM_COL32(255, 40, 40, 200) : IM_COL32(60, 255, 60, 200);
            DrawBox(draw, shape.lo, shape.hi, boxColor, selected ? 2.5f : 1.5f);
        }

        const bool showIcon = !shape.model || g_showIcons || zone;
        if (showIcon && shape.iconOnScreen) {
            const f32 radius = selected ? 8.0f : (isHovered ? 7.0f : 5.0f);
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
            if (selected) draw->AddCircle(shape.icon, radius + 7.0f, IM_COL32(255, 255, 255, 255), 0, 2.0f);
        }
        else if (shape.model && shape.onScreen && LE::IsDeleted(object)) {
            const ImVec2 c((shape.smin.x + shape.smax.x) * 0.5f, (shape.smin.y + shape.smax.y) * 0.5f);
            draw->AddLine(ImVec2(c.x - 10, c.y - 10), ImVec2(c.x + 10, c.y + 10), IM_COL32(255, 40, 40, 255), 3.0f);
            draw->AddLine(ImVec2(c.x - 10, c.y + 10), ImVec2(c.x + 10, c.y - 10), IM_COL32(255, 40, 40, 255), 3.0f);
        }

        if (g_showLabels || selected || isHovered) {
            const std::string label = std::string(object.root->GetName()) + "  (" + LE::DescribeObject(object) + ")";
            ImVec2 at = shape.icon;
            if (shape.model && shape.onScreen && !zone) at = ImVec2(shape.smin.x, shape.smin.y - 16.0f);
            else at = ImVec2(at.x + 10.0f, at.y - 8.0f);
            DrawLabel(draw, at, label);
        }
    }

    // Gizmo on the object's start position (where it is placed in the level).
    const WDBParameterObject* selected = FindSelected(objects);
    ImVec2 center, ends[3];
    f32 worldLength = 0.0f;
    const bool gizmo = selected && !LE::IsDeleted(*selected) && GizmoAxes(selected->root->pos, center, ends, worldLength);
    static const ImU32 axisColors[3] = { IM_COL32(255, 60, 60, 255), IM_COL32(60, 255, 60, 255), IM_COL32(60, 120, 255, 255) };
    int hoveredAxis = -1;
    if (gizmo) {
        for (const Shape& shape : shapes) {
            if (shape.index < 0 || &objects[shape.index] != selected || !shape.model || !shape.onScreen) continue;
            // The live model may have walked away from its start position.
            const ImVec2 foot((shape.smin.x + shape.smax.x) * 0.5f, shape.smax.y);
            if (Length(ImVec2(foot.x - center.x, foot.y - center.y)) > 30.0f) draw->AddLine(center, foot, IM_COL32(255, 255, 255, 120), 1.0f);
        }
        for (int a = 0; a < 3; ++a) {
            if (DistanceToSegment(mouse, center, ends[a]) < 7.0f && Length(ImVec2(ends[a].x - center.x, ends[a].y - center.y)) > 4.0f) {
                hoveredAxis = a;
            }
        }
        if (std::fabs(mouse.x - center.x) < 7.0f && std::fabs(mouse.y - center.y) < 7.0f) hoveredAxis = 3;
        if (io.WantCaptureMouse) hoveredAxis = -1;
        for (int a = 0; a < 3; ++a) {
            const bool active = (g_drag == static_cast<DragMode>(static_cast<int>(DragMode::AxisX) + a)) || hoveredAxis == a;
            const ImU32 col = active ? IM_COL32(255, 255, 255, 255) : axisColors[a];
            draw->AddLine(center, ends[a], col, 3.0f);
            draw->AddCircleFilled(ends[a], 5.0f, col);
        }
        const bool planeActive = g_drag == DragMode::PlaneXZ || hoveredAxis == 3;
        draw->AddRectFilled(ImVec2(center.x - 6, center.y - 6), ImVec2(center.x + 6, center.y + 6),
                            planeActive ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 220, 60, 255));
    }

    // Mouse: start a gizmo drag, or pick an object.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse && g_drag == DragMode::None) {
        if (gizmo && hoveredAxis >= 0) {
            g_drag = hoveredAxis == 3 ? DragMode::PlaneXZ : static_cast<DragMode>(static_cast<int>(DragMode::AxisX) + hoveredAxis);
            g_dragMouseStart = mouse;
            g_dragStartPos = selected->root->pos;
            for (int a = 0; a < 3; ++a) g_dragAxisScreen[a] = ImVec2(ends[a].x - center.x, ends[a].y - center.y);
            g_dragAxisLength = worldLength;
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
            g_drag = DragMode::None;
            MarkChanged();
        }
        else {
            const ImVec2 d(mouse.x - g_dragMouseStart.x, mouse.y - g_dragMouseStart.y);
            LVector target = g_dragStartPos;
            if (g_drag == DragMode::PlaneXZ) {
                const ImVec2 u = g_dragAxisScreen[0];
                const ImVec2 v = g_dragAxisScreen[2];
                const f32 det = u.x * v.y - u.y * v.x;
                if (std::fabs(det) > 1.0f) {
                    const f32 ka = (d.x * v.y - d.y * v.x) / det;
                    const f32 kb = (u.x * d.y - u.y * d.x) / det;
                    target.x = Snap(g_dragStartPos.x + static_cast<s32>(ka * g_dragAxisLength));
                    target.z = Snap(g_dragStartPos.z + static_cast<s32>(kb * g_dragAxisLength));
                }
            }
            else {
                const int axis = static_cast<int>(g_drag) - static_cast<int>(DragMode::AxisX);
                const ImVec2 sv = g_dragAxisScreen[axis];
                const f32 len2 = sv.x * sv.x + sv.y * sv.y;
                if (len2 > 1.0f) {
                    const f32 t = (d.x * sv.x + d.y * sv.y) / len2 * g_dragAxisLength;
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
    if (Player* player = Player::s_player) {
        f32 fx, fy, fz;
        LE::GetCameraForward(fx, fy, fz);
        const f32 floorY = static_cast<f32>(player->pos.y);
        if (cam.valid && !LE::IsPlayMode() && std::fabs(fy) > 0.05f) {
            const f32 t = (floorY - cam.y) / fy;
            if (t > 100.0f && t < 12000.0f) {
                point = { static_cast<s32>(cam.x + fx * t), static_cast<s32>(floorY), static_cast<s32>(cam.z + fz * t) };
            }
            else point.y = player->pos.y;
        }
        else if (LE::IsPlayMode() || !cam.valid) {
            point = { player->pos.x + 300, player->pos.y, player->pos.z };
        }
        else point.y = player->pos.y;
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
    if (count == 0) SetStatus(Text("No changes: this level is back to the original.", "3E_LE_NOCHANGE"), false);
    else SetStatus(Format("Saved %d object(s) to %s", "3E_LE_SAVED", static_cast<int>(count), path.c_str()), false);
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
    selected->root->field44 = (selected->root->field44 + amount) & 4095;
    MarkChanged();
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
        if (LE::Undo()) MarkChanged();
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
    if (!ctrl && ImGui::IsKeyPressed(ImGuiKey_R, false)) RotateSelected(objects, io.KeyShift ? -1024 : 1024);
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
    ImGui::InputText(Label("Mod", "3E_LE_MODNAME", "3E_LE_ModName").c_str(), g_modName, sizeof(g_modName));
    ImGui::SameLine();
    if (ImGui::Button(Label("Save", "3E_LE_SAVE", "3E_LE_Save").c_str())) Save(false);
    ImGui::SameLine();
    if (ImGui::Button(Label("Apply (save + reload)", "3E_LE_APPLY", "3E_LE_Apply").c_str())) Save(true);
    ImGui::SameLine();
    ImGui::BeginDisabled(!LE::CanUndo());
    if (ImGui::Button(Label("Undo", "3E_LE_UNDO", "3E_LE_Undo").c_str())) {
        if (LE::Undo()) MarkChanged();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(Label("Discard", "3E_LE_DISCARD", "3E_LE_Discard").c_str())) {
        if (LE::ReloadCurrentPetal()) SetStatus(Text("Unsaved changes discarded.", "3E_LE_DISCARDED"), false);
    }
    ImGui::SameLine();
    if (ImGui::Button(Label("Exit editor", "3E_LE_EXIT", "3E_LE_Exit").c_str())) LE::SetEditorOpen(false);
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
                MarkChanged();
            }
        }
        else {
            int value = static_cast<int>(attrib.value);
            if (ImGui::InputInt(label, &value)) {
                attrib.value = static_cast<u32>(value);
                MarkChanged();
            }
        }
        ImGui::PopID();
    }
    ImGui::TreePop();
}

void DrawProperties(const std::vector<WDBParameterObject>& objects) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x - 350.0f, viewport->Pos.y + 140.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(340.0f, 460.0f), ImGuiCond_FirstUseEver);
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
    ImGui::Separator();

    int pos[3] = { root->pos.x, root->pos.y, root->pos.z };
    if (ImGui::DragInt3(Label("Position", "3E_LE_POS", "3E_LE_Pos").c_str(), pos, 4.0f)) {
        LE::CommitRemembered();
        LE::MoveObject(object, { pos[0], pos[1], pos[2] });
        MarkChanged();
    }
    int fields[3] = { root->field40, root->field44, root->field48 };
    if (ImGui::DragInt3(Label("Rotation / extra", "3E_LE_FIELDS", "3E_LE_Fields").c_str(), fields, 16.0f)) {
        LE::CommitRemembered();
        root->field40 = fields[0];
        root->field44 = fields[1];
        root->field48 = fields[2];
        MarkChanged();
    }
    int type = root->type, subType = root->subType;
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::InputInt(Label("Type", "3E_LE_TYPE", "3E_LE_Type").c_str(), &type)) {
        LE::CommitRemembered();
        root->type = static_cast<u16>(std::clamp(type, 0, 0xFFFF));
        MarkChanged();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::InputInt(Label("Subtype", "3E_LE_SUBTYPE", "3E_LE_Subtype").c_str(), &subType)) {
        LE::CommitRemembered();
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
    if (ImGui::Button(Label("Duplicate (Ctrl+D)", "3E_LE_DUP", "3E_LE_Dup").c_str())) DuplicateSelected(objects, false);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!LE::CanDelete(object) || LE::IsDeleted(object));
    if (ImGui::Button(Label("Delete (Del)", "3E_LE_DEL", "3E_LE_Del").c_str())) DeleteSelected(objects);
    ImGui::EndDisabled();
    if (ImGui::Button(Label("Revert to original", "3E_LE_REVERT", "3E_LE_Revert").c_str())) {
        LE::RevertObject(object);
        MarkChanged();
    }
    if (Player* player = Player::s_player) {
        ImGui::SameLine();
        if (ImGui::Button(Label("Move to Jackie", "3E_LE_TOJACKIE", "3E_LE_ToJackie").c_str())) {
            LE::BeginEdit(object);
            LE::MoveObject(object, player->pos);
            MarkChanged();
        }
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
            { "Delete, Ctrl+D, Ctrl+Z", "3E_LE_K_EDIT", "delete, duplicate, undo" },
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
    if (ImGui::Button(Label("Load", "3E_LE_LOAD", "3E_LE_LoadBtn").c_str())) {
        World* world = g_game ? g_game->GetWorld() : nullptr;
        const GameState state = g_game ? g_game->GetState() : GameState::PrePlay;
        if (!world || (state != GameState::PrePlay && state != GameState::Play)) {
            SetStatus(Text("Start a game first, then load a level from here.", "3E_LE_NEEDGAME"), true);
            return;
        }
        const LevelChoice& choice = kLevels[g_levelChoice];
        const s32 levelIndex = world->LevelIDToIndex(choice.levelID);
        if (levelIndex < 0) {
            SetStatus(Text("This level is not available.", "3E_LE_NOLEVEL"), true);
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
}

} // namespace

namespace ThreeChanLevelEditorUI {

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
        LE::SetEditorOpen(!open);
    }
    if (!LE::HasCapture()) {
        ImGui::TextDisabled("%s", Text("Load a level to start editing.", "3E_LE_START").c_str());
    }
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
}

void DrawEditor() {
    if (!LE::IsEditorOpen()) return;

    if (!LE::IsEditorModeActive()) {
        // Waiting for a level in Play state (loading, menu, cutscene...).
        g_drag = DragMode::None;
        ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(Label("Level Editor", "3E_LE_TAB", "3E_LE_Toolbar").c_str())) {
            ImGui::TextWrapped("%s", Text("The editor starts when a level is being played. Load a level:", "3E_LE_WAIT").c_str());
            DrawLevelPicker();
            if (ImGui::Button(Label("Exit editor", "3E_LE_EXIT", "3E_LE_Exit").c_str())) LE::SetEditorOpen(false);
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
    DrawToolbar(objects);
    DrawOutliner(objects);
    DrawProperties(objects);
    DrawAddBar(objects);
    DrawHelp();
}

}
