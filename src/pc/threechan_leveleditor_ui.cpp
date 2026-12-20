#include "pc/threechan_leveleditor_ui.h"
#include "pc/imgui_localization.h"

#include "ai/player.h"
#include "extra/threechan_leveleditor.h"
#include "gen/database.h"
#include "gen/game.h"
#include "gen/world.h"
#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

using ImGuiLocalization::Label;
using ImGuiLocalization::Text;

struct LevelChoice {
    s32 levelID;
    s32 petalIndex;
    const char* label;
};

// Same order as the DebugUI level selector.
const LevelChoice kLevels[] = {
    { 1, 0, "Chinatown 1" },
    { 1, 1, "Chinatown 2" },
    { 1, 2, "Chinatown 3" },
    { 11, 0, "Chinatown Boss" },
    { 2, 0, "Waterfront 1" },
    { 2, 1, "Waterfront 2" },
    { 2, 2, "Waterfront 3" },
    { 12, 0, "Waterfront Boss" },
    { 3, 0, "Sewer 1" },
    { 3, 1, "Sewer 2" },
    { 3, 2, "Sewer 3" },
    { 13, 0, "Sewer Boss" },
    { 4, 0, "Roof Top 1" },
    { 4, 1, "Roof Top 2" },
    { 4, 2, "Roof Top 3" },
    { 14, 0, "Roof Top Boss" },
    { 5, 0, "Factory 1" },
    { 5, 1, "Factory 2" },
    { 5, 2, "Factory 3" },
    { 8, 0, "Factory Boss" },
    { 6, 0, "Special Level" },
};

const char* kKinds[] = { "all", "point", "line", "path", "sphere", "volume", "mesh", "block" };

int g_levelChoice = 0;
int g_kindFilter = 0;
char g_nameFilter[64] = "";
bool g_sortByDistance = true;
bool g_changedOnly = false;
int g_dragSpeed = 4;
char g_modName[49] = "3EChanLevels";

std::string g_selectedKind;
std::string g_selectedName;
u32 g_selectedOrdinal = 0;
bool g_hasSelection = false;

std::string g_status;
bool g_statusIsError = false;

u32 g_cachedChanged = 0;
int g_changedRefreshFrames = 0;

bool ContainsNoCase(const char* text, const char* needle) {
    if (!needle || !needle[0]) return true;
    if (!text) return false;
    const size_t n = std::strlen(needle);
    for (const char* p = text; *p; ++p) {
        size_t i = 0;
        while (i < n && p[i]
               && std::tolower(static_cast<unsigned char>(p[i]))
                      == std::tolower(static_cast<unsigned char>(needle[i]))) {
            ++i;
        }
        if (i == n) return true;
    }
    return false;
}

f64 DistanceToPlayer(const DBRoot* root) {
    const Player* player = Player::s_player;
    if (!player || !root) return 0.0;
    const f64 dx = static_cast<f64>(root->pos.x) - player->pos.x;
    const f64 dy = static_cast<f64>(root->pos.y) - player->pos.y;
    const f64 dz = static_cast<f64>(root->pos.z) - player->pos.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

bool IsSelected(const WDBParameterObject& object) {
    return g_hasSelection && object.kind && object.root
        && g_selectedKind == object.kind
        && g_selectedName == object.root->GetName()
        && g_selectedOrdinal == object.ordinal;
}

void Select(const WDBParameterObject& object) {
    g_selectedKind = object.kind;
    g_selectedName = object.root->GetName();
    g_selectedOrdinal = object.ordinal;
    g_hasSelection = true;
}

void SetStatus(const std::string& message, bool isError) {
    g_status = message;
    g_statusIsError = isError;
}

void MarkChangedDirty() {
    g_changedRefreshFrames = 0;
}

bool DragVector(const char* label, LVector& value) {
    int v[3] = { static_cast<int>(value.x), static_cast<int>(value.y), static_cast<int>(value.z) };
    if (!ImGui::DragInt3(label, v, static_cast<float>(g_dragSpeed))) return false;
    value.x = v[0];
    value.y = v[1];
    value.z = v[2];
    return true;
}

void DrawLevelPicker() {
    const int levelCount = static_cast<int>(sizeof(kLevels) / sizeof(kLevels[0]));
    g_levelChoice = std::clamp(g_levelChoice, 0, levelCount - 1);

    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::BeginCombo(Label("Level", "3E_LE_LEVEL", "3E_LE_LevelCombo").c_str(), kLevels[g_levelChoice].label)) {
        for (int i = 0; i < levelCount; ++i) {
            const bool selected = (i == g_levelChoice);
            if (ImGui::Selectable(kLevels[i].label, selected)) g_levelChoice = i;
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    ImGui::SameLine();
    if (ImGui::Button(Label("Load for editing", "3E_LE_LOAD", "3E_LE_LoadBtn").c_str())) {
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
        MarkChangedDirty();
        SetStatus(Text("Loading level...", "3E_LE_LOADING"), false);
    }
}

std::vector<WDBParameterObject> FilteredObjects(const std::vector<WDBParameterObject>& objects) {
    std::vector<WDBParameterObject> result;
    result.reserve(objects.size());
    for (const WDBParameterObject& object : objects) {
        if (g_kindFilter > 0 && std::strcmp(object.kind, kKinds[g_kindFilter]) != 0) continue;
        if (!ContainsNoCase(object.root->GetName(), g_nameFilter)) continue;
        if (g_changedOnly && !ThreeChanLevelEditor::IsChanged(object)) continue;
        result.push_back(object);
    }
    if (g_sortByDistance && Player::s_player) {
        std::stable_sort(result.begin(), result.end(),
                         [](const WDBParameterObject& a, const WDBParameterObject& b) {
                             return DistanceToPlayer(a.root) < DistanceToPlayer(b.root);
                         });
    }
    return result;
}

void DrawObjectList(const std::vector<WDBParameterObject>& objects) {
    ImGui::SetNextItemWidth(110.0f);
    ImGui::Combo(Label("Kind", "3E_LE_KIND", "3E_LE_KindCombo").c_str(), &g_kindFilter, kKinds,
                 static_cast<int>(sizeof(kKinds) / sizeof(kKinds[0])));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160.0f);
    ImGui::InputText(Label("Name", "3E_LE_NAME", "3E_LE_NameFilter").c_str(), g_nameFilter, sizeof(g_nameFilter));
    ImGui::Checkbox(Label("Nearest to Jackie first", "3E_LE_NEAREST", "3E_LE_Nearest").c_str(), &g_sortByDistance);
    ImGui::SameLine();
    ImGui::Checkbox(Label("Changed only", "3E_LE_CHONLY", "3E_LE_ChangedOnly").c_str(), &g_changedOnly);

    const std::vector<WDBParameterObject> filtered = FilteredObjects(objects);
    ImGui::TextDisabled("%s", ImGuiLocalization::Format("%d object(s)", "3E_LE_COUNT", static_cast<int>(filtered.size())).c_str());

    if (ImGui::BeginChild("3E_LE_Objects", ImVec2(0.0f, 200.0f), true)) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(filtered.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const WDBParameterObject& object = filtered[i];
                char line[192];
                std::snprintf(line, sizeof(line), "%s %-6s %s #%u   (%.0f)##obj%d",
                              ThreeChanLevelEditor::IsChanged(object) ? "*" : " ",
                              object.kind, object.root->GetName(), object.ordinal,
                              DistanceToPlayer(object.root), i);
                if (ImGui::Selectable(line, IsSelected(object))) Select(object);
            }
        }
    }
    ImGui::EndChild();
}

void DrawAttributes(DBRoot* root, bool& edited) {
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
                ThreeChanLevelEditor::SetAttributeString(root, i, buffer);
                edited = true;
            }
        }
        else {
            int value = static_cast<int>(attrib.value);
            if (ImGui::InputInt(label, &value)) {
                attrib.value = static_cast<u32>(value);
                edited = true;
            }
        }
        ImGui::PopID();
    }
    ImGui::TreePop();
}

void DrawSelectedObject(const std::vector<WDBParameterObject>& objects) {
    const WDBParameterObject* selected = nullptr;
    for (const WDBParameterObject& object : objects) {
        if (IsSelected(object)) {
            selected = &object;
            break;
        }
    }
    if (!selected) {
        ImGui::TextDisabled("%s", Text("Select an object from the list.", "3E_LE_PICK").c_str());
        return;
    }

    DBRoot* root = selected->root;
    bool edited = false;

    ImGui::Text("%s  %s  #%u", selected->kind, root->GetName(), selected->ordinal);
    if (ThreeChanLevelEditor::IsChanged(*selected)) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.2f, 1.0f), "%s", Text("(changed)", "3E_LE_CHANGED").c_str());
    }

    ImGui::SetNextItemWidth(120.0f);
    ImGui::SliderInt(Label("Drag speed", "3E_LE_SPEED", "3E_LE_Speed").c_str(), &g_dragSpeed, 1, 64);

    edited |= DragVector(Label("Position", "3E_LE_POS", "3E_LE_Pos").c_str(), root->pos);

    int fields[3] = { root->field40, root->field44, root->field48 };
    if (ImGui::DragInt3(Label("Fields (rotation/extra)", "3E_LE_FIELDS", "3E_LE_Fields").c_str(), fields,
                        static_cast<float>(g_dragSpeed))) {
        root->field40 = fields[0];
        root->field44 = fields[1];
        root->field48 = fields[2];
        edited = true;
    }

    int type = root->type;
    int subType = root->subType;
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::InputInt(Label("Type", "3E_LE_TYPE", "3E_LE_Type").c_str(), &type)) {
        root->type = static_cast<u16>(std::clamp(type, 0, 0xFFFF));
        edited = true;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::InputInt(Label("Subtype", "3E_LE_SUBTYPE", "3E_LE_Subtype").c_str(), &subType)) {
        root->subType = static_cast<u16>(std::clamp(subType, 0, 0xFFFF));
        edited = true;
    }

    if (std::strcmp(selected->kind, "sphere") == 0) {
        DBSphere* sphere = static_cast<DBSphere*>(root);
        int radius = sphere->radius;
        if (ImGui::DragInt(Label("Radius", "3E_LE_RADIUS", "3E_LE_Radius").c_str(), &radius,
                           static_cast<float>(g_dragSpeed), 0, 1 << 24)) {
            sphere->radius = radius;
            edited = true;
        }
    }
    else if (std::strcmp(selected->kind, "volume") == 0 || std::strcmp(selected->kind, "block") == 0) {
        DBVolume* volume = static_cast<DBVolume*>(root);
        edited |= DragVector(Label("Bounds min", "3E_LE_BMIN", "3E_LE_BMin").c_str(), volume->bboxMin);
        edited |= DragVector(Label("Bounds max", "3E_LE_BMAX", "3E_LE_BMax").c_str(), volume->bboxMax);
    }

    DrawAttributes(root, edited);

    if (Player* player = Player::s_player) {
        if (ImGui::Button(Label("Move to Jackie", "3E_LE_TOJACKIE", "3E_LE_ToJackie").c_str())) {
            root->pos = player->pos;
            edited = true;
        }
        ImGui::SameLine();
        if (ImGui::Button(Label("Teleport Jackie here", "3E_LE_TELEPORT", "3E_LE_Teleport").c_str())) {
            player->Teleport(root->pos);
        }
        ImGui::SameLine();
    }
    if (ImGui::Button(Label("Revert object", "3E_LE_REVERT", "3E_LE_Revert").c_str())) {
        ThreeChanLevelEditor::RevertObject(*selected);
        edited = true;
    }

    if (edited) MarkChangedDirty();
}

void DrawSaveSection() {
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputText(Label("Mod name", "3E_LE_MODNAME", "3E_LE_ModName").c_str(), g_modName, sizeof(g_modName));

    auto save = [](bool reload) {
        std::string path;
        std::string error;
        u32 count = 0;
        if (!ThreeChanLevelEditor::SaveMod(g_modName, path, count, error)) {
            SetStatus(Text(error.c_str(), nullptr), true);
            return;
        }
        if (count == 0) {
            SetStatus(Text("No changes: this level is back to the original.", "3E_LE_NOCHANGE"), false);
        }
        else {
            SetStatus(ImGuiLocalization::Format("Saved %d object(s) to %s", "3E_LE_SAVED",
                                                static_cast<int>(count), path.c_str()),
                      false);
        }
        if (reload && !ThreeChanLevelEditor::ReloadCurrentPetal()) {
            SetStatus(Text("Saved, but the level could not be reloaded now.", "3E_LE_NORELOAD"), true);
        }
    };

    if (ImGui::Button(Label("Save mod", "3E_LE_SAVE", "3E_LE_Save").c_str())) save(false);
    ImGui::SameLine();
    if (ImGui::Button(Label("Save and reload level", "3E_LE_SAVERELOAD", "3E_LE_SaveReload").c_str())) save(true);
    ImGui::SameLine();
    if (ImGui::Button(Label("Discard (reload)", "3E_LE_DISCARD", "3E_LE_Discard").c_str())) {
        if (ThreeChanLevelEditor::ReloadCurrentPetal()) {
            SetStatus(Text("Unsaved changes discarded.", "3E_LE_DISCARDED"), false);
        }
    }

    ImGui::TextDisabled("%s", Text("Changes appear in the game after the level reloads. Original game files are never modified.",
                                   "3E_LE_NOTE").c_str());
}

} // namespace

namespace ThreeChanLevelEditorUI {

void DrawTab() {
    DrawLevelPicker();
    ImGui::Separator();

    if (!ThreeChanLevelEditor::HasCapture()) {
        ImGui::TextDisabled("%s", Text("Load a level to start editing.", "3E_LE_START").c_str());
    }
    else {
        if (g_changedRefreshFrames-- <= 0) {
            g_cachedChanged = ThreeChanLevelEditor::CountChanged();
            g_changedRefreshFrames = 30;
        }
        ImGui::Text("%s", ImGuiLocalization::Format("Editing level %d, part %u  |  %d changed object(s)", "3E_LE_EDITING",
                                                    static_cast<int>(ThreeChanLevelEditor::CapturedLevelID()),
                                                    static_cast<unsigned>(ThreeChanLevelEditor::CapturedPetalIndex() + 1),
                                                    static_cast<int>(g_cachedChanged)).c_str());

        const std::vector<WDBParameterObject> objects = ThreeChanLevelEditor::CollectLiveObjects();
        DrawObjectList(objects);
        ImGui::Separator();
        DrawSelectedObject(objects);
        ImGui::Separator();
        DrawSaveSection();
    }

    if (!g_status.empty()) {
        if (g_statusIsError) ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", g_status.c_str());
        else ImGui::TextColored(ImVec4(0.5f, 1.0f, 0.5f, 1.0f), "%s", g_status.c_str());
    }
}

}
