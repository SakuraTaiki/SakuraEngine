// ============================================================================
// ファイルの役割: 16×16タイル基準のステージ編集、保存・読込、ゲームプレイ実行を統括する。
// 構成上の位置付け: ヘッダーで宣言した機能を実装し、外部公開する責務と内部処理を分離する。
// 実装時の注意: GPU・ファイル・入力など外部状態を扱う処理では、初期化済みかと失敗時の戻り値を確認する。
// ============================================================================
#include "StageEditor.h"

#include "ModelManager.h"
#include "Object3dCommon.h"
#include "Camera.h"
#include "Input.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cfloat>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <optional>
#include <stdexcept>
#include <string_view>
#include "Json.h"

#ifdef USE_IMGUI
#include "externals/imgui/imgui.h"
#endif

namespace {
void LoadGameplayTuning(PlayerTuning& player, EnemyTuning& enemy) {
    player = {};
    enemy = {};
    std::ifstream input("Resources/Settings/GameplayTuning.json");
    if (!input) return;
    const auto root = nlohmann::json::parse(input, nullptr, false);
    if (!root.is_object()) return;
    const auto readNumber = [](const nlohmann::json& group, const char* key,
        float& target, float minimum, float maximum) {
        const auto value = group.find(key);
        if (value == group.end() || !value->is_number()) return;
        const double number = value->get<double>();
        if (std::isfinite(number) && number >= minimum && number <= maximum)
            target = static_cast<float>(number);
    };
    if (const auto group = root.find("player"); group != root.end() && group->is_object()) {
        readNumber(*group, "move_speed", player.moveSpeed, 0.1f, 40.0f);
        readNumber(*group, "climb_speed", player.climbSpeed, 0.1f, 30.0f);
        readNumber(*group, "jump_speed", player.jumpSpeed, 0.1f, 35.0f);
        readNumber(*group, "gravity", player.gravity, 0.1f, 100.0f);
        readNumber(*group, "air_dash_speed", player.airDashSpeed, 0.1f, 60.0f);
        if (const auto frames = group->find("air_dash_frames");
            frames != group->end() && frames->is_number_integer()) {
            const double value = frames->get<double>();
            if (value >= 1 && value <= 60) player.airDashFrames = static_cast<int>(value);
        }
    }
    if (const auto group = root.find("enemy"); group != root.end() && group->is_object()) {
        readNumber(*group, "walker_speed", enemy.walkerSpeed, 0.0f, 20.0f);
        readNumber(*group, "flyer_horizontal_range", enemy.flyerHorizontalRange, 0.0f, 20.0f);
        readNumber(*group, "flyer_vertical_range", enemy.flyerVerticalRange, 0.0f, 20.0f);
        readNumber(*group, "chaser_detect_distance", enemy.chaserDetectDistance, 0.1f, 50.0f);
        readNumber(*group, "chaser_lose_distance", enemy.chaserLoseDistance, 0.1f, 60.0f);
        readNumber(*group, "chaser_pursuit_speed", enemy.chaserPursuitSpeed, 0.0f, 20.0f);
        readNumber(*group, "chaser_return_speed", enemy.chaserReturnSpeed, 0.0f, 20.0f);
        if (enemy.chaserLoseDistance <= enemy.chaserDetectDistance) {
            enemy.chaserDetectDistance = EnemyTuning{}.chaserDetectDistance;
            enemy.chaserLoseDistance = EnemyTuning{}.chaserLoseDistance;
        }
    }
}

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTitleGateBurstTime = 0.24f;
constexpr float kTitleGateX = 4.35f;
constexpr float kTitleGateY = -0.89f;
constexpr float kTitleGateZ = 23.2f;
constexpr float kPrismCoverTime = 0.58f;
constexpr float kPrismSwitchTime = 0.67f;
constexpr float kPrismRevealTime = 0.76f;
constexpr float kPrismEndTime = 1.34f;

void DrawPrismWipe(ImDrawList& draw, float x, float y, float width, float height, float time) {
    constexpr ImU32 mask = IM_COL32(30, 20, 59, 255);
    const ImVec2 minimum{x, y};
    const ImVec2 maximum{x + width, y + height};
    const ImVec2 center{x + width * 0.5f, y + height * 0.5f};
    const float unit = (std::min)(width, height);
    draw.PushClipRect(minimum, maximum, true);
    if (time >= kPrismCoverTime && time <= kPrismRevealTime) {
        draw.AddRectFilled(minimum, maximum, mask);
    } else {
        const bool closing = time < kPrismCoverTime;
        const float linear = closing ? 1.0f - time / kPrismCoverTime
            : (time - kPrismRevealTime) / (kPrismEndTime - kPrismRevealTime);
        const float t = std::clamp(linear, 0.0f, 1.0f);
        const float aperture = t * t * t;
        // 閉じるときに90度、開くときにさらに90度。同じ向きへ回り続ける。
        const float angle = (closing ? 1.0f - t : 1.0f + t) * kPi * 0.5f;
        const float cs = std::cos(angle);
        const float sn = std::sin(angle);
        constexpr float prismAspect = 0.72f;
        // |dx| / (radius * aspect) + |dy| / radius = 1 がプリズムの輪郭。
        // 回転角にかかわらず、最大半径で必ず画面の四隅を内包する。
        const float radius = 0.5f * std::hypot(width, height) *
            std::hypot(1.0f / prismAspect, 1.0f) + 2.0f;
        const auto rotate = [&](float dx, float dy) {
            return ImVec2{center.x + dx * cs - dy * sn, center.y + dx * sn + dy * cs};
        };
        const auto corners = [&](float scale) {
            const float ry = radius * scale;
            const float rx = ry * prismAspect;
            return std::array<ImVec2, 4>{{
                rotate(0.0f, -ry), rotate(rx, 0.0f),
                rotate(0.0f, ry), rotate(-rx, 0.0f),
            }};
        };
        const auto outside = corners(1.02f);
        const auto inside = corners(aperture);
        // 内側は塗らず、遷移前後の実画面をプリズム形の窓から見せる。
        // 隣接する四角形の継ぎ目に半透明の線が出ないよう、塗りのAAだけ一時的に切る。
        const ImDrawListFlags flags = draw.Flags;
        draw.Flags &= ~ImDrawListFlags_AntiAliasedFill;
        for (size_t i = 0; i < outside.size(); ++i) {
            const size_t next = (i + 1) % outside.size();
            draw.AddQuadFilled(outside[i], outside[next], inside[next], inside[i], mask);
        }
        draw.Flags = flags;
        if (aperture > 0.002f) {
            const float fade = std::clamp(t * 7.0f, 0.0f, 1.0f);
            const auto rim = [&](ImU32 color, float thickness) {
                draw.AddQuad(inside[0], inside[1], inside[2], inside[3], color, thickness);
            };
            rim(IM_COL32(154, 74, 255, static_cast<int>(46 * fade)), unit * 0.023f);
            rim(IM_COL32(87, 176, 255, static_cast<int>(110 * fade)), unit * 0.010f);
            rim(IM_COL32(208, 249, 255, static_cast<int>(245 * fade)), unit * 0.003f);

            // 輪郭に沿って色の違う光を走らせ、回転と別の動きを重ねる。
            for (int i = 0; i < 4; ++i) {
                const float along = std::fmod(time * 6.0f + i, 4.0f);
                const size_t edge = static_cast<size_t>(along);
                const ImVec2& a = inside[edge];
                const ImVec2& b = inside[(edge + 1) % inside.size()];
                const float f = along - static_cast<float>(edge);
                const ImVec2 head{a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f};
                draw.AddCircleFilled(head, unit * 0.009f,
                    IM_COL32(170, 156, 255, static_cast<int>(75 * fade)), 12);
                draw.AddCircleFilled(head, unit * 0.0035f,
                    IM_COL32(235, 253, 255, static_cast<int>(255 * fade)), 8);
            }
        }
    }
    // 全面を覆った瞬間を小さな結晶で印象づけ、開く間に光片を外へ逃がす。
    // フラッシュでゲーム画面を覆い直さず、装飾は中央付近に留める。
    if (time >= kPrismCoverTime && time < kPrismRevealTime + 0.34f) {
        const float bloom = std::clamp((time - kPrismCoverTime) / 0.075f, 0.0f, 1.0f);
        const float release = std::clamp((time - kPrismRevealTime) / 0.34f, 0.0f, 1.0f);
        const float opacity = bloom * (1.0f - release) * (1.0f - release);
        const float ry = unit * 0.080f * bloom * (1.0f + 0.40f * release);
        const float rx = ry * 0.72f;
        const ImVec2 top{center.x, center.y - ry}, right{center.x + rx, center.y};
        const ImVec2 bottom{center.x, center.y + ry}, left{center.x - rx, center.y};
        const int alpha = static_cast<int>(250 * opacity);
        draw.AddCircleFilled(center, ry * 1.40f,
            IM_COL32(126, 84, 255, static_cast<int>(34 * opacity)), 40);
        draw.AddTriangleFilled(top, right, center, IM_COL32(219, 252, 255, alpha));
        draw.AddTriangleFilled(right, bottom, center, IM_COL32(87, 172, 255, alpha));
        draw.AddTriangleFilled(bottom, left, center, IM_COL32(163, 104, 252, alpha));
        draw.AddTriangleFilled(left, top, center, IM_COL32(128, 230, 255, alpha));
        draw.AddQuad(top, right, bottom, left, IM_COL32(224, 250, 255, alpha), 2.0f);
        for (int i = 0; i < 12; ++i) {
            const float angle = kPi * (static_cast<float>(i) / 6.0f + 0.15f * release);
            const float speed = 0.19f + 0.09f * (i % 3);
            const float distance = unit * (0.08f * bloom + speed * release);
            const float cs = std::cos(angle), sn = std::sin(angle);
            const ImVec2 head{center.x + cs * distance, center.y + sn * distance};
            const float length = unit * (0.007f + 0.032f * release);
            const ImVec2 tail{head.x - cs * length, head.y - sn * length};
            draw.AddLine(tail, head, i % 2 == 0 ? IM_COL32(126, 225, 255, alpha)
                : IM_COL32(211, 155, 255, alpha), unit * 0.003f);
        }
    }
    draw.PopClipRect();
}
constexpr size_t kGuideOutlineDirections = 8;
constexpr size_t kGuideNameOutlineSlot = 6;
constexpr size_t kGuideHeaderOutlineSlot = 7;
constexpr size_t kGuideStageOutlineSlot = 8;

// The guide faces the camera with a 90-degree X rotation: local Z is screen height.
void PlaceGuideLabel(Object3d& label, Vector2 localZ, const Vector3& center,
    float targetHeight, float depthScale, float fallbackScale) {
    const float height = localZ.y - localZ.x;
    const float scale = height > 0.001f ? targetHeight / height : fallbackScale;
    label.SetPosition({center.x, center.y + (localZ.x + localZ.y) * 0.5f * scale, center.z});
    label.SetRotation({1.57079632679f, 0.0f, 0.0f});
    label.SetScale({scale, depthScale, scale});
}
constexpr char kActionParticleDirectory[] = "Resources/Particles/Action";
constexpr float kTitleBounceDuration = 0.22f;
constexpr float kTitleStorageStart = 0.18f;
constexpr float kTitleStorageDelay = 0.055f;
constexpr float kTitleStorageDuration = 0.20f;

// 左端、右端、左から2文字目、右から2文字目……の順番を返す。
// 偶数番を左、奇数番を右へ割り当てることで、最後は中央の文字になる。
float GetTitleStorageOrder(size_t index, size_t letterCount) {
    const size_t half = letterCount / 2;
    return static_cast<float>(index < half
        ? index * 2
        : (letterCount - 1 - index) * 2 + 1);
}

const StageEditor::ItemDefinition kItems[] = {
    {1, "プリズム遺跡の床", StageEditor::Category::Basic, "Resources/Block/PrismRuin", "prism_ruin_ground.obj", {1,1,1,1}, {2.0f,0.5f,1.0f}, {}, {}, {0.5f,2.0f,1.0f}},
    {2, "壁", StageEditor::Category::Basic, "Resources/Editor", "joint_box.obj", {0.72f,0.34f,0.22f,1}, {1.0f,2.0f,1.0f}},
    {3, "レンガ", StageEditor::Category::Basic, "Resources/Editor", "joint_box.obj", {0.72f,0.28f,0.18f,1}, {1.0f,1.0f,1.0f}},
    {4, "Pブロック", StageEditor::Category::Basic, "Resources/Editor", "joint_box.obj", {0.25f,0.55f,0.95f,1}, {1,1,1}},
    {5, "Pブロック（オン）", StageEditor::Category::Basic, "Resources/Editor", "joint_box.obj", {0.3f,0.9f,1,1}, {1,1,1}},
    {6, "崩れるタイル", StageEditor::Category::Basic, "Resources/Editor", "joint_box.obj", {0.72f,0.55f,0.3f,1}, {1,0.4f,1}},
    {7, "氷ブロック", StageEditor::Category::Basic, "Resources/Editor", "joint_box.obj", {0.65f,0.9f,1,0.85f}, {1,1,1}},
    {8, "移動床", StageEditor::Category::Basic, "Resources/Editor", "joint_box.obj", {0.62f,0.32f,0.95f,1}, {2,0.3f,1}},
    {9, "プリズムの鍵付き扉", StageEditor::Category::Gimmick, "Resources/Gimmick/PrismLockedDoor", "prism_locked_door.obj", {1,1,1,1}, {1.0f,3.0f,0.45f}, {}, {}, {1.0f,0.333333f,2.222222f}, {1,1,1}},
    {10, "時限ブロック", StageEditor::Category::Basic, "Resources/Editor", "joint_box.obj", {0.9f,0.35f,0.65f,1}, {1,1,1}},
    {11, "オンブロック", StageEditor::Category::Basic, "Resources/Editor", "joint_box.obj", {0.95f,0.2f,0.2f,1}, {1,1,1}},
    {12, "オフブロック", StageEditor::Category::Basic, "Resources/Editor", "joint_box.obj", {0.2f,0.45f,0.95f,1}, {1,1,1}},
    {13, "透明ブロック", StageEditor::Category::Basic, "Resources/Editor", "joint_box.obj", {0.7f,0.8f,1,0.4f}, {1,1,1}},
    {14, "はしご", StageEditor::Category::Gimmick, "Resources/Editor", "joint_box.obj", {0.65f,0.4f,0.18f,1}, {0.5f,1.5f,0.2f}},
    {15, "星", StageEditor::Category::Gimmick, "Resources/Editor", "ico_sphere.obj", {1,0.9f,0.15f,1}, {0.45f,0.45f,0.45f}},
    {16, "バブル", StageEditor::Category::Gimmick, "Resources/Editor", "ico_sphere.obj", {0.45f,0.85f,1,0.65f}, {0.55f,0.55f,0.55f}},
    {17, "プリズムゴール", StageEditor::Category::Gimmick, "Resources/Goal/PrismBeacon", "prism_beacon.obj", {1,1,1,1}, {0.3f,2,0.3f}, {}, {}, {3.333333f,0.5f,3.333333f}, {6.0f,1.0f,4.0f}},
    {18, "扉", StageEditor::Category::Gimmick, "Resources/Editor", "joint_box.obj", {0.45f,0.2f,0.08f,1}, {0.8f,1.5f,0.2f}},
    {19, "Pスイッチ", StageEditor::Category::Gimmick, "Resources/Editor", "joint_box.obj", {0.15f,0.45f,0.95f,1}, {0.8f,0.25f,0.8f}},
    {20, "プリズムの鍵", StageEditor::Category::Gimmick, "Resources/Gimmick/PrismKey", "prism_key.obj", {1,1,1,1}, {0.55f,0.55f,0.35f}, {}, {}, {1,1,1}, {1,1,1}},
    {21, "オン・オフスイッチ", StageEditor::Category::Gimmick, "Resources/Editor", "joint_box.obj", {0.9f,0.25f,0.25f,1}, {0.8f,0.35f,0.8f}},
    {22, "クラッシュキューブ", StageEditor::Category::Enemy, "Resources/Enemy/CrashCube", "crash_cube.obj", {1,1,1,1}, {0.9f,0.65f,0.8f}, {}, {}, {1,1,1}, {0.9f,0.65f,0.8f}},
    {23, "プリズムグライダー", StageEditor::Category::Enemy, "Resources/Enemy/PrismGlider", "prism_glider.obj", {1,1,1,1}, {0.8f,0.65f,0.8f}, {}, {}, {1,1,1}, {0.75f,0.65f,0.75f}},
    {24, "追跡する敵", StageEditor::Category::Enemy, "Resources/Editor", "ico_sphere.obj", {0.95f,0.15f,0.15f,1}, {0.65f,0.65f,0.65f}},
    {25, "プレイヤー開始位置", StageEditor::Category::System, "Resources/Editor", "ico_sphere.obj", {0.2f,0.72f,1,1}, {0.5f,0.5f,0.5f}},
    {27, "トゲ", StageEditor::Category::Gimmick, "Resources/Editor", "ico_sphere.obj", {0.95f,0.18f,0.18f,1}, {0.45f,0.45f,0.45f}},
    {28, "崩れる床", StageEditor::Category::Gimmick, "Resources/Block/FallingRuin", "falling_ruin_idle.obj", {1,1,1,1}, {1.0f,0.3f,1.0f}, {}, {}, {1.0f,3.333333f,1.0f}},
    {29, "プリズムジャンプ台", StageEditor::Category::Gimmick, "Resources/Gimmick/PrismSpringPad", "prism_spring_pad_idle.obj", {1,1,1,1}, {0.9f,0.2f,1.0f}, {}, {}, {1.0f,5.0f,1.136f}},
    {30, "ベルトコンベア", StageEditor::Category::Gimmick, "Resources/Editor", "joint_box.obj", {0.95f,0.72f,0.12f,1}, {1.0f,0.22f,1.0f}},
    {31, "セーブ旗", StageEditor::Category::System, "Resources/System/PrismSaveFlag", "prism_save_flag_inactive.obj", {1,1,1,1}, {0.35f,1.2f,0.35f}, {}, {}, {2.5f,0.833f,2.5f}},
};

using Course = ClearPresentationController::Course;
struct ReleaseStageData {
    const char* path;
    const char* label;
    const char* guideTitle;
    const wchar_t* recordFile;
    Course course;
    bool unlocksStageTwo;
};
// 配置・初期位置は各ステージのJSON、画面間で共有する値はこの一覧で管理する。
constexpr ReleaseStageData kReleaseStages[] = {
    {"Resources/Stages/Stage1.json", "STAGE 1", "STAGE 1 GIMMICKS", L"stage1.txt", Course::Stage1, true},
    {"Resources/Stages/Stage2.json", "STAGE 2", "STAGE 2 GIMMICKS", L"stage2.txt", Course::Stage2, false},
};
const ReleaseStageData& GetReleaseStage(int index) {
    return kReleaseStages[std::clamp(index, 0, static_cast<int>(std::size(kReleaseStages)) - 1)];
}

struct GuideTransform {
    Vector3 offset;
    Vector3 rotation;
    Vector3 scale;
};
struct GuideEntryData {
    int itemId;
    int category;
    const char* labelStem;
    const char* directory;
    const char* file;
    float previewScale;
    float thumbnailScale;
    std::optional<GuideTransform> previewOverride = {};
    std::optional<GuideTransform> thumbnailOverride = {};
};
constexpr GuideEntryData kGuideEntries[] = {
    {28, 0, "stage1_falling_floor", "Resources/Block/FallingRuin", "falling_ruin_idle.obj", 2.05f, 0.86f},
    {29, 1, "stage1_spring_pad", "Resources/Gimmick/PrismSpringPad", "prism_spring_pad_idle.obj", 2.00f, 0.86f},
    {20, 2, "stage2_key", "Resources/Gimmick/PrismKey", "prism_key.obj", 2.15f, 0.92f},
    {9, 3, "stage2_locked_door", "Resources/Gimmick/PrismLockedDoor", "prism_locked_door.obj", 1.32f, 0.56f},
    {22, 4, "stage2_crash_cube", "Resources/Enemy/CrashCube", "crash_cube.obj", 1.80f, 0.76f},
    {23, 4, "stage2_glider", "Resources/Enemy/PrismGlider", "prism_glider.obj", 1.85f, 0.78f},
    {31, 5, "stage1_save_flag", "Resources/System/PrismSaveFlag", "prism_save_flag_inactive.obj", 1.35f, 0.58f},
    {17, 5, "stage1_goal", "Resources/Goal/PrismBeacon", "prism_beacon.obj", 1.18f, 0.48f,
        GuideTransform{{0, -0.66f, 0}, {0, -0.20f, 0}, {1.85f, 1.85f, 1.30f}},
        GuideTransform{{0, -0.69f * 0.37f, 0}, {0, -0.14f, 0}, {0.69f, 0.69f, 0.69f * 0.72f}}},
};
constexpr size_t kGuideEntryCount = std::size(kGuideEntries);
constexpr const char* kGuideDetails[][2] = {
    {"乗ると床が揺れ、\n少し遅れて落ちます。", "The floor shakes underfoot,\nthen drops."},
    {"台に乗ると、\n高く跳び上がります。", "Step on the pad\nto launch upward."},
    {"拾った鍵で、\n鍵付きドアを開けられます。", "Pick up the key\nto open a locked door."},
    {"鍵を持って近づくと、\nドアが開きます。", "Approach with a key\nto open the door."},
    {"地面を往復します。\n動きを見て飛び越えましょう。", "It patrols the ground.\nTime your jump to clear it."},
    {"空中を移動します。\nジャンプするときは注意。", "It moves through the air.\nWatch its path when jumping."},
    {"旗に触れると、\n復活する場所が変わります。", "Touch the flag\nto set a respawn point."},
    {"ゴールにたどり着くと、\nステージクリアです。", "Reach the goal\nto clear the stage."},
};
static_assert(std::size(kGuideDetails) == kGuideEntryCount);

using Flow = StageEditor::GameFlowState;
struct ScreenParticleCue {
    Flow screen;
    const char* asset;
    Vector3 offset;
    Vector4 color;
    int count;
    float speed, scale, upwardBias, life, interval;
    size_t burstLimit; // 0: repeat while on this screen
    float horizontalStep;
    size_t horizontalCycle;
};
constexpr ScreenParticleCue kScreenParticleCues[] = {
    {Flow::Title, "title_glint.obj", {3.0f, -2.0f, 21.0f}, {0.30f, 0.78f, 1.0f, 1.0f},
        3, 0.65f, 0.075f, 0.85f, 1.20f, 0.80f, 0, 0.45f, 4},
    {Flow::Clear, "clear_confetti.obj", {4.1f, -1.6f, 21.0f}, {1.0f, 0.69f, 0.18f, 1.0f},
        10, 2.0f, 0.11f, 1.65f, 1.15f, 0.24f, 4, 0.0f, 1},
    {Flow::GameOver, "defeat_shard.obj", {3.6f, 0.8f, 21.0f}, {0.88f, 0.23f, 0.28f, 1.0f},
        9, 1.4f, 0.10f, -0.25f, 1.05f, 0.18f, 2, 0.0f, 1},
};
constexpr float kStageUnlockDuration = 1.35f;

struct CourseRecordResult {
    std::optional<uint64_t> best;
    bool improved = false;
};

CourseRecordResult RecordCourseTime(const wchar_t* recordFile, uint64_t elapsedCentiseconds) {
    if (!recordFile) return {};
    try {
        namespace fs = std::filesystem;
        wchar_t localAppData[32768]{};
        const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, 32768);
        if (length == 0 || length >= 32768) return {};
        const auto directory = fs::path(localAppData) / L"PrismPassage" / L"Records";
        const auto path = directory / recordFile;
        const uint64_t time = (std::min)(elapsedCentiseconds, uint64_t{599999});
        CourseRecordResult result;
        {
            std::ifstream input(path);
            uint64_t stored{};
            if (input >> stored && stored <= 599999) {
                input >> std::ws;
                if (input.eof()) result.best = stored;
            }
        }
        if (result.best && time >= *result.best) return result;
        std::error_code error;
        fs::create_directories(directory, error);
        if (error) return result;
        // Keep the old record intact if writing the replacement fails.
        auto temporary = path;
        temporary += L".tmp";
        {
            std::ofstream output(temporary, std::ios::trunc);
            output << time << '\n';
            output.close();
            if (!output) return result;
        }
        if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return result;
        return {time, result.best.has_value()};
    } catch (const std::exception&) {
        return {};
    }
}

float DistanceSquared(const Vector3& a, const Vector3& b) {
    const float x=a.x-b.x, y=a.y-b.y, z=a.z-b.z;
    return x*x+y*y+z*z;
}

Vector4 TransformPoint4(const Vector4& value, const Matrix4x4& matrix) {
    return {
        value.x * matrix.m[0][0] + value.y * matrix.m[1][0] + value.z * matrix.m[2][0] + value.w * matrix.m[3][0],
        value.x * matrix.m[0][1] + value.y * matrix.m[1][1] + value.z * matrix.m[2][1] + value.w * matrix.m[3][1],
        value.x * matrix.m[0][2] + value.y * matrix.m[1][2] + value.z * matrix.m[2][2] + value.w * matrix.m[3][2],
        value.x * matrix.m[0][3] + value.y * matrix.m[1][3] + value.z * matrix.m[2][3] + value.w * matrix.m[3][3]
    };
}
}

// 処理概要: StageEditorが担当する「GridToWorld」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
Vector3 StageEditor::GridToWorld(int gridX, int gridY, float z) {
    return {
        (static_cast<float>(gridX) + 0.5f) * kTileWorldSize,
        (static_cast<float>(gridY) + 0.5f) * kTileWorldSize,
        z
    };
}

// 処理概要: StageEditorが担当する「TileIndex」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
int StageEditor::TileIndex(int gridX, int gridY) const {
    if (gridX < 0 || gridY < 0 || gridX >= stageWidth_ || gridY >= stageHeight_) {
        return -1;
    }
    return gridY * stageWidth_ + gridX;
}

// 処理概要: 外部から必要な状態またはリソース参照を取得する。
// 注意事項: 返す参照やポインターの寿命は所有オブジェクトに従う。
int StageEditor::GetTileAt(int gridX, int gridY) const {
    const int index = TileIndex(gridX, gridY);
    return index >= 0 && index < static_cast<int>(tiles_.size()) ? tiles_[index] : 0;
}

// 処理概要: 現在の状態が指定された条件を満たすか判定する。
// 注意事項: 状態を変更せず、判定結果だけを返す。
bool StageEditor::IsSolidTile(int gridX, int gridY) const {
    return GetTileCollisionType(gridX, gridY) == TileCollisionType::Solid;
}

// 処理概要: 外部から必要な状態またはリソース参照を取得する。
// 注意事項: 返す参照やポインターの寿命は所有オブジェクトに従う。
StageEditor::TileCollisionType StageEditor::GetTileCollisionType(int gridX, int gridY) const {
    // Keep collision semantics separate from the visual item ID. Future tiles
    // such as ladders, one-way platforms and slopes can be added here without
    // rewriting player movement.
    const int index = TileIndex(gridX, gridY);
    if (index >= 0 && index < static_cast<int>(runtimeTileActive_.size()) &&
        runtimeTileActive_[index] == 0) {
        return TileCollisionType::Empty;
    }
    switch (GetTileAt(gridX, gridY)) {
    case 0:
        return TileCollisionType::Empty;
    case 11:
        return onOffActive_ ? TileCollisionType::Solid : TileCollisionType::Empty;
    case 12:
        return onOffActive_ ? TileCollisionType::Empty : TileCollisionType::Solid;
    default:
        return TileCollisionType::Solid;
    }
}

// 処理概要: 現在の状態が指定された条件を満たすか判定する。
// 注意事項: 状態を変更せず、判定結果だけを返す。
bool StageEditor::IsTileItem(int itemId) const {
    switch (itemId) {
    case 1:  // Ground
    case 2:  // Wall
    case 3:  // Brick
    case 6:  // Crumbling Floor
    case 7:  // Ice Block
    case 11: // On Block
    case 12: // Off Block
    case 13: // Transparent Block
        return true;
    default:
        return false;
    }
}

// 処理概要: 利用する依存オブジェクトとGPU・ゲーム状態を初期化する。
// 注意事項: 他の更新・描画処理より先に一度だけ呼び出す。
std::unique_ptr<Object3d> StageEditor::CreateUnlitObject(Model* model) const {
    auto object = std::make_unique<Object3d>();
    object->Initialize(object3dCommon_);
    object->SetModel(model);
    object->SetEnableLighting(false);
    object->SetEnvironmentTexture(environmentTexture_);
    object->SetEnvironmentCoefficient(0.0f);
    return object;
}

void StageEditor::Initialize(Object3dCommon* common, uint32_t environmentTexture, float environmentCoefficient) {
    LoadGameplayTuning(playerTuning_, enemyTuning_);
    object3dCommon_=common;
    environmentTexture_=environmentTexture;
    environmentCoefficient_=environmentCoefficient;
    stageObjectFactory_ = std::make_unique<ModelStageObjectFactory>(
        object3dCommon_, environmentTexture_, environmentCoefficient_);
#if !defined(USE_IMGUI) || defined(PLAYER_RELEASE)
    // Release builds do not provide the editor UI, so starting in Editor
    // mode would leave the placement cursor visible with no way to enter
    // gameplay. Start directly in the runtime mode instead.
    mode_=Mode::GamePlay;
#endif
    ModelManager::Load("Resources/Editor", "joint_box.obj");
    ModelManager::Load("Resources/Editor", "ico_sphere.obj");
    // タイトルは文字ごとのOBJとして読み込み、各文字を独立して動かす。
    constexpr size_t titleLetterCount = 12;
    titleLetterObjects_.reserve(titleLetterCount);
    for (size_t i = 0; i < titleLetterCount; ++i) {
        char fileName[64]{};
        std::snprintf(fileName, sizeof(fileName), "title_letter_%02zu.obj", i);
        titleLetterObjects_.push_back(CreateUnlitObject(ModelManager::Load("Resources/Title", fileName)));
    }

    const auto createUnlitAsset = [&](const char* directory, const char* fileName) {
        return CreateUnlitObject(ModelManager::Load(directory, fileName));
    };
    titlePromptObject_ = createUnlitAsset("Resources/Title", "press_enter.obj");
    if (const auto* model = titlePromptObject_->GetModel()) {
        titlePromptZRange_ = model->GetLocalZRange();
    }
    stageSelectStage1Object_ = createUnlitAsset(
        "Resources/UI/StageSelect", "stage_1.obj");
    controlsScreenObject_ = createUnlitAsset("Resources/UI/Controls", "controls.obj");
    stageSelectStage2Object_ = createUnlitAsset(
        "Resources/UI/StageSelect", "stage_2.obj");
    for (int i = 0; i < 26; ++i) {
        stageLockLinks_.push_back(createUnlitAsset(
            "Resources/UI/StageSelect", "stage_chain_link.obj"));
    }
    stageLockBody_ = createUnlitAsset("Resources/UI/StageSelect", "stage_lock_body.obj");
    stageLockShackle_ = createUnlitAsset("Resources/UI/StageSelect", "stage_lock_shackle.obj");
    pauseRestartObject_ = createUnlitAsset(
        "Resources/UI/PauseMenu", "pause_restart.obj");
    pauseBackToSelectObject_ = createUnlitAsset(
        "Resources/UI/PauseMenu", "pause_back_to_select.obj");
    objectivePickupKeyObject_ = createUnlitAsset(
        "Resources/UI/Objective", "objective_pickup_key.obj");
    objectiveReachGoalObject_ = createUnlitAsset(
        "Resources/UI/Objective", "objective_reach_goal.obj");
    if (const auto* model = objectivePickupKeyObject_->GetModel()) {
        objectivePickupKeyZRange_ = model->GetLocalZRange();
    }
    if (const auto* model = objectiveReachGoalObject_->GetModel()) {
        objectiveReachGoalZRange_ = model->GetLocalZRange();
    }
    stagePreviewObject_ = createUnlitAsset(
        "Resources/UI/StagePreview", "stage_preview.obj");
    clearPresentation_.Initialize(object3dCommon_, environmentTexture_);
    for (const auto& entry : kGuideEntries) {
        const std::string file = std::string(entry.labelStem) + "_name.obj";
        gimmickGuideTextObjects_.push_back(createUnlitAsset("Resources/UI/GimmickGuide", file.c_str()));
        const auto* model = gimmickGuideTextObjects_.back()->GetModel();
        gimmickGuideTextZRanges_.push_back(model ? model->GetLocalZRange() : Vector2{});
    }
    constexpr const char* headerFiles[] = {"guide_header.obj", "guide_stage1.obj", "guide_stage2.obj"};
    for (size_t i = 0; i < std::size(headerFiles); ++i) {
        auto& header = gimmickGuideHeaderObjects_[i];
        header = createUnlitAsset("Resources/UI/GimmickGuide", headerFiles[i]);
        if (const auto* model = header->GetModel()) gimmickGuideHeaderZRanges_[i] = model->GetLocalZRange();
    }
    for (size_t i = 0; i < (kGuideStageOutlineSlot + 1) * kGuideOutlineDirections; ++i) {
        auto outline = std::make_unique<Object3d>();
        outline->Initialize(object3dCommon_);
        outline->SetEnableLighting(false);
        outline->SetColor({0.016f, 0.022f, 0.055f, 1.0f});
        gimmickGuideTextOutlineObjects_.push_back(std::move(outline));
    }
    constexpr const char* guideCategoryFiles[] = {
        "category_platform.obj", "category_movement.obj", "category_item.obj",
        "category_mechanism.obj", "category_enemy.obj", "category_progress.obj"
    };
    for (const char* fileName : guideCategoryFiles) {
        gimmickGuideCategoryObjects_.push_back(createUnlitAsset(
            "Resources/UI/GimmickGuide", fileName));
        const auto* model = gimmickGuideCategoryObjects_.back()->GetModel();
        gimmickGuideCategoryZRanges_.push_back(model ? model->GetLocalZRange() : Vector2{});
    }
    for (const auto& model : kGuideEntries) {
        auto guideObject = createUnlitAsset(model.directory, model.file);
        guideObject->SetEnableLighting(!model.previewOverride);
        guideObject->SetEnvironmentCoefficient(model.previewOverride ? 0.0f : environmentCoefficient_);
        gimmickGuideIconObjects_.push_back(std::move(guideObject));

        auto thumbnailObject = createUnlitAsset(model.directory, model.file);
        thumbnailObject->SetEnableLighting(!model.thumbnailOverride);
        thumbnailObject->SetEnvironmentCoefficient(model.thumbnailOverride ? 0.0f : environmentCoefficient_);
        gimmickGuideThumbnailObjects_.push_back(std::move(thumbnailObject));
    }
    constexpr const char* countdownModelFiles[] = {
        "countdown_1.obj", "countdown_2.obj", "countdown_3.obj"
    };
    countdownDigitObjects_.reserve(std::size(countdownModelFiles));
    for (const char* modelFile : countdownModelFiles) {
        countdownDigitObjects_.push_back(createUnlitAsset("Resources/Title", modelFile));
    }
    // 発生フレームでディスク読み込みを行わないよう、演出素材を先読みする。
    for (const char* asset : {"title_glint.obj", "title_launch.obj", "countdown_spark.obj",
        "clear_confetti.obj", "defeat_shard.obj", "floor_chip.obj", "unlock_sliver.obj",
        "key_glint.obj", "spring_streak.obj", "save_prism.obj", "dash_streak.obj",
        "jump_streak.obj", "landing_dust.obj", "checkpoint_light.obj", "goal_firework.obj"}) {
        ModelManager::Load(kActionParticleDirectory, asset);
    }
    Model* respawnFragmentModel = ModelManager::Load(kActionParticleDirectory, "respawn_fragment.obj");
    constexpr Vector3 respawnDirections[] = {
        {-0.95f, 0.75f, 0.10f}, {-0.55f, 1.00f, -0.08f},
        {-0.15f, 0.82f, 0.12f}, {0.25f, 1.05f, -0.10f},
        {0.65f, 0.88f, 0.08f}, {0.98f, 0.62f, -0.12f},
        {-0.82f, 0.25f, -0.06f}, {-0.35f, 0.38f, 0.10f},
        {0.42f, 0.30f, -0.08f}, {0.84f, 0.18f, 0.06f}
    };
    constexpr Vector3 assemblyOffsets[] = {
        {-0.24f, 0.24f, 0.0f}, {0.0f, 0.24f, 0.0f}, {0.24f, 0.24f, 0.0f},
        {-0.24f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {0.24f, 0.0f, 0.0f},
        {-0.24f, -0.24f, 0.0f}, {0.0f, -0.24f, 0.0f}, {0.24f, -0.24f, 0.0f},
        {0.0f, 0.48f, 0.0f}
    };
    constexpr Vector4 respawnColors[] = {
        {0.62f, 0.30f, 1.0f, 1.0f},
        {0.12f, 0.88f, 1.0f, 1.0f},
        {0.95f, 0.98f, 1.0f, 1.0f}
    };
    respawnEffectBlocks_.reserve(std::size(respawnDirections));
    for (size_t i = 0; i < std::size(respawnDirections); ++i) {
        RespawnEffectBlock block{};
        block.object = std::make_unique<Object3d>();
        block.object->Initialize(object3dCommon_);
        block.object->SetModel(respawnFragmentModel);
        block.object->SetEnableLighting(false);
        block.object->SetEnvironmentTexture(environmentTexture_);
        block.object->SetEnvironmentCoefficient(0.0f);
        block.direction = respawnDirections[i];
        block.assemblyOffset = assemblyOffsets[i];
        block.color = respawnColors[i % std::size(respawnColors)];
        block.rotationSpeed = 2.8f + static_cast<float>(i % 5) * 0.55f;
        respawnEffectBlocks_.push_back(std::move(block));
    }
#ifdef PLAYER_RELEASE
    // 球体をカメラから異なる距離に配置する。毎フレーム生成せず、同じ粒を使い回す。
    constexpr Vector3 ambientBlockOffsets[] = {
        {-8.4f,  3.8f, 24.0f}, {-6.9f, -1.9f, 25.5f}, {-5.4f,  4.5f, 27.0f},
        {-3.8f, -3.9f, 26.0f}, {-2.4f,  3.6f, 28.0f}, {-0.8f, -4.5f, 24.8f},
        { 1.0f,  4.4f, 26.8f}, { 2.6f, -3.7f, 28.2f}, { 4.1f,  3.7f, 25.2f},
        { 5.7f, -2.6f, 27.5f}, { 7.2f,  4.2f, 24.5f}, { 8.6f, -1.4f, 26.5f},
        {-9.2f,  0.7f, 28.5f}, {-4.7f,  0.2f, 29.0f}, { 4.9f,  0.5f, 29.2f},
        { 9.3f,  1.3f, 28.0f},
        {-7.8f,  2.2f, 28.8f}, {-6.0f, -3.1f, 25.0f}, {-4.1f,  4.1f, 24.8f},
        {-2.5f, -4.4f, 29.4f}, { 2.4f,  4.3f, 28.5f}, { 4.0f, -4.0f, 26.2f},
        { 6.3f, -3.3f, 28.4f}, { 7.9f,  2.2f, 29.0f}
    };
    constexpr Vector4 ambientBlockColors[] = {
        {0.77f, 0.48f, 1.00f, 1.00f},
        {0.36f, 0.88f, 1.00f, 1.00f},
        {1.00f, 0.80f, 0.44f, 1.00f}
    };
    Model* titleSparkleSphere = ModelManager::Load(kActionParticleDirectory, "title_sparkle_sphere.obj");
    titleAmbientBlocks_.reserve(std::size(ambientBlockOffsets));
    for (size_t i = 0; i < std::size(ambientBlockOffsets); ++i) {
        TitleAmbientBlock block{};
        block.object = CreateUnlitObject(titleSparkleSphere);
        block.highlight = CreateUnlitObject(titleSparkleSphere);
        block.baseOffset = ambientBlockOffsets[i];
        block.color = ambientBlockColors[i % std::size(ambientBlockColors)];
        block.phase = static_cast<float>(i) * 0.73f;
        block.speed = 0.55f + static_cast<float>(i % 5) * 0.09f;
        block.scale = 0.033f + static_cast<float>(i % 4) * 0.012f;
        titleAmbientBlocks_.push_back(std::move(block));
    }
#endif
    Model* cursorFrameModel=ModelManager::Load("Resources/Editor","placement_cursor_frame.obj");
    cursorFrameObject_=std::make_unique<Object3d>();
    cursorFrameObject_->Initialize(object3dCommon_);
    cursorFrameObject_->SetModel(cursorFrameModel);
    cursorFrameObject_->SetColor({0.0f,0.0f,0.0f,1.0f});
    cursorFrameObject_->SetEnableLighting(false);
    cursorFrameObject_->SetEnvironmentTexture(environmentTexture_);
    cursorFrameObject_->SetEnvironmentCoefficient(0.0f);
    playerObject_=std::make_unique<Object3d>();
    ModelManager::Load("Resources/Goal/PrismBeacon", "prism_beacon_frame.obj");
    goalDoorObject_ = std::make_unique<Object3d>();
    goalDoorObject_->Initialize(object3dCommon_);
    goalDoorObject_->SetModel(ModelManager::Load("Resources/Goal/PrismBeacon", "prism_beacon_door.obj"));
    goalDoorObject_->SetEnableLighting(false);
    playerObject_->Initialize(object3dCommon_);
    // 正式自機モデルは既存の1タイル当たり判定内に収まる寸法で作成している。
    // 通常配色は専用テクスチャで表現し、Object3dの色は状態演出にだけ使用する。
    playerIdleModel_ = ModelManager::Load("Resources/Player", "prism_runner_idle.obj");
    playerObject_->SetModel(playerIdleModel_);
    for (int i = 0; i < kPlayerWalkPoseCount; ++i) {
        char filename[40];
        std::snprintf(filename, sizeof(filename), "prism_runner_walk_%02d.obj", i);
        playerWalkModels_[i] = ModelManager::Load("Resources/Player", filename);
    }
    playerJumpModel_ = ModelManager::Load("Resources/Player", "prism_runner_jump.obj");
    playerJumpBoostModel_ = ModelManager::Load("Resources/Player", "prism_runner_jump_boost.obj");
    playerJumpMidModel_ = ModelManager::Load("Resources/Player", "prism_runner_jump_mid.obj");
    playerVerticalJumpModel_ = ModelManager::Load("Resources/Player", "prism_runner_jump_vertical.obj");
    playerVerticalBoostModel_ = ModelManager::Load("Resources/Player", "prism_runner_jump_vertical_boost.obj");
    playerVerticalMidModel_ = ModelManager::Load("Resources/Player", "prism_runner_jump_vertical_mid.obj");
    playerFallModel_ = ModelManager::Load("Resources/Player", "prism_runner_fall.obj");
    playerLandModel_ = ModelManager::Load("Resources/Player", "prism_runner_land.obj");
    for (int i = 0; i < 10; ++i) {
        titleDioramaTiles_.push_back(createUnlitAsset(
            "Resources/Block/PrismRuin", "prism_ruin_ground.obj"));
    }
    titleDioramaGate_ = createUnlitAsset("Resources/Goal/PrismBeacon", "prism_beacon_frame.obj");
    titleDioramaDoor_ = createUnlitAsset("Resources/Goal/PrismBeacon", "prism_beacon_door.obj");
    titleDioramaRunner_ = createUnlitAsset("Resources/Player", "prism_runner_idle.obj");
    titleDioramaJet_ = createUnlitAsset(kActionParticleDirectory, "spring_streak.obj");
    playerObject_->SetColor({1.0f,1.0f,1.0f,1.0f});
    playerObject_->SetEnableLighting(false);
    playerObject_->SetEnvironmentTexture(environmentTexture_);
    playerObject_->SetEnvironmentCoefficient(0.0f);
    goalPreviewArrowObject_=std::make_unique<Object3d>();
    goalPreviewArrowObject_->Initialize(object3dCommon_);
    goalPreviewArrowObject_->SetModel(ModelManager::Load("Resources/Goal/PrismArrow", "prism_goal_arrow.obj"));
    goalPreviewArrowObject_->SetColor({1.0f,1.0f,1.0f,1.0f});
    goalPreviewArrowObject_->SetEnableLighting(false);
    goalPreviewArrowObject_->SetEnvironmentTexture(environmentTexture_);
    goalPreviewArrowObject_->SetEnvironmentCoefficient(0.0f);
    goalPreviewLabelObject_=std::make_unique<Object3d>();
    goalPreviewLabelObject_->Initialize(object3dCommon_);
    goalPreviewLabelObject_->SetModel(ModelManager::Load("Resources/Goal/PrismLabel", "prism_goal_label.obj"));
    goalPreviewLabelObject_->SetColor({1.0f,1.0f,1.0f,1.0f});
    goalPreviewLabelObject_->SetEnableLighting(false);
    goalPreviewLabelObject_->SetEnvironmentTexture(environmentTexture_);
    goalPreviewLabelObject_->SetEnvironmentCoefficient(0.0f);
    NewStage();
    RefreshStageFiles();
    LoadPlaylist();
    RefreshSaveDataAvailability();
    // 解放は今回の起動中だけ保持する。旧セーブファイルは読み書きしない。
    stageTwoUnlocked_ = false;
    stageTwoUnlockTime_ = 0.0f;
#if !defined(USE_IMGUI) || defined(PLAYER_RELEASE)
    // Release版はエディターやプレイリストの選択状態に依存させず、
    // 製品版ステージ一覧の先頭を読み込む。
    // ビルド後はResourcesフォルダーごとexeの隣へコピーされるため、
    // 開発環境と配布用exeのどちらでも同じ相対パスを使用できる。
    const char* releaseStagePath = GetReleaseStage(0).path;
    if (LoadStage(releaseStagePath)) {
        mode_ = Mode::GamePlay;
        gameFlowState_ = GameFlowState::Title;
        titleLetterAnimationTimer_ = 0.0f;
        status_ = std::string("製品版ステージを読み込みました：") + releaseStagePath;
    } else {
        // 読み込みに失敗しても不正な別ステージへ切り替えず、原因をデバッガへ通知する。
        const std::string message = std::string("Release startup failed: ") +
            releaseStagePath + " could not be loaded.\n";
        OutputDebugStringA(message.c_str());
    }
#endif
}

// 処理概要: 所有しているリソースと実行状態を安全に終了する。
// 注意事項: 再初期化やアプリ終了時に参照を残さない。
void StageEditor::Finalize() {
    titleAmbientBlocks_.clear();
    titleDioramaTiles_.clear();
    titleDioramaGate_.reset();
    titleDioramaDoor_.reset();
    titleGateTransition_ = 0.0f;
    titleDioramaRunner_.reset();
    titleDioramaJet_.reset();
    titleDioramaTime_ = 0.0f;
    titleDioramaJetVisible_ = false;
    respawnEffectBlocks_.clear();
    titleStartParticles_.clear();
    titlePromptObject_.reset();
    stageSelectStage1Object_.reset();
    controlsScreenObject_.reset();
    stageSelectStage2Object_.reset();
    stageLockLinks_.clear();
    stageLockBody_.reset();
    stageLockShackle_.reset();
    pauseRestartObject_.reset();
    pauseBackToSelectObject_.reset();
    objectivePickupKeyObject_.reset();
    objectiveReachGoalObject_.reset();
    stagePreviewObject_.reset();
    clearPresentation_.Finalize();
    gimmickGuideIconObjects_.clear();
    gimmickGuideThumbnailObjects_.clear();
    gimmickGuideTextObjects_.clear();
    gimmickGuideTextOutlineObjects_.clear();
    gimmickGuideCategoryObjects_.clear();
    for (auto& header : gimmickGuideHeaderObjects_) header.reset();
    gimmickGuideCategoryZRanges_.clear();
    gimmickGuideTextZRanges_.clear();
    countdownDigitObjects_.clear();
    titleLetterObjects_.clear();
    playerObject_.reset();
    goalDoorObject_.reset();
    goalPreviewArrowObject_.reset();
    goalPreviewLabelObject_.reset();
    cursorFrameObject_.reset();
    cursorObject_.reset();
    tileObjects_.clear();
    objects_.clear();
    placements_.clear();
    stageObjectFactory_.reset();
    object3dCommon_=nullptr;
}

// 処理概要: フレーム入力と経過時間を反映し、担当する状態を更新する。
// 注意事項: 描画前に呼び出し、前フレームの状態との順序を保つ。
void StageEditor::Update(Input* input) {
    if (!active_) {
        return;
    }

    constexpr float deltaTime = 1.0f / 60.0f;
    if (fallingFloorHintTime_ > 0.0f) {
        // 閉じる入力はこの小窓だけで消費し、同じフレームでポーズを開かない。
        if (input && input->TriggerKey(DIK_ESCAPE)) CloseFallingFloorHint();
        else fallingFloorHintTime_ += deltaTime;
        return;
    }
    lifeChangeTimer_ = (std::max)(0.0f, lifeChangeTimer_ - deltaTime);
    if (mode_ == Mode::GamePlay) {
        if (prismTransitionActive_) UpdatePrismTransition(deltaTime);
        else UpdateGameFlow(input);
    }
    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::GimmickGuide) {
        gimmickGuidePulseTimer_ += deltaTime;
    }
    const bool movementHudActive = mode_ == Mode::GamePlay &&
        gameFlowState_ == GameFlowState::Playing && !prismTransitionActive_ && input != nullptr;
    movementKeyA_ = movementHudActive && input->PushKey(DIK_A);
    movementKeyD_ = movementHudActive && input->PushKey(DIK_D);
    movementKeySpace_ = movementHudActive && input->PushKey(DIK_SPACE);
    movementKeyShift_ = movementHudActive &&
        (input->PushKey(DIK_LSHIFT) || input->PushKey(DIK_RSHIFT));
    movementButtonRb_ = movementHudActive &&
        input->PushGamepadButton(XINPUT_GAMEPAD_RIGHT_SHOULDER);
    if (movementHudActive) {
        movementHudPlayingTime_ += deltaTime;
    }
    if (!prismTransitionActive_) UpdateGoalFireworks(deltaTime);
    else if (gameFlowState_ == GameFlowState::Clear && !prismTransitionOnCovered_) {
        const Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
        clearPresentation_.Update(deltaTime, camera, false);
    }
    UpdateTitleDiorama(deltaTime);
    UpdateScreenParticles(deltaTime);
    UpdateTitleStartParticles(deltaTime);
    UpdateGoalPreviewEffect();
    if (stagePreviewObject_ && mode_ == Mode::GamePlay &&
        gameFlowState_ == GameFlowState::IntroCamera) {
        Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
        if (camera) {
            const Vector3& cameraPosition = camera->GetTranslate();
            const float progress = GetIntroCameraProgress();
            const float appear = std::clamp(progress / 0.10f, 0.0f, 1.0f);
            const float disappear = 1.0f - std::clamp((progress - 0.88f) / 0.10f, 0.0f, 1.0f);
            const float alpha = appear * disappear;
            const float eased = 1.0f - std::pow(1.0f - appear, 3.0f);
            const float pulse = 0.5f + 0.5f * std::sin(runtimeTime_ * 2.8f);
            const float scale = (0.72f + eased * 0.18f) * (1.0f + pulse * 0.025f);
            stagePreviewObject_->SetPosition({
                cameraPosition.x,
                cameraPosition.y + 3.62f + (1.0f - eased) * 0.24f,
                cameraPosition.z + 21.35f + (1.0f - eased) * 2.0f
            });
            stagePreviewObject_->SetRotation({kPi * 0.5f, 0.0f, 0.0f});
            stagePreviewObject_->SetScale({-scale, scale, scale});
            stagePreviewObject_->SetColor({0.35f, 0.90f + pulse * 0.08f, 1.0f, alpha});
            stagePreviewObject_->Update();
        }
    }
    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Playing &&
        !prismTransitionActive_ && !respawnEffectActive_) UpdateRuntimeObjects(deltaTime);
    for (auto& object:tileObjects_) if(object) object->Update();
    for (auto& object:objects_) if(object) object->Update();
    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Playing &&
        !prismTransitionActive_) {
        // Count playable frames only; freeze at goal contact, before the exit animation.
        if (!goalReached_) ++clearPlayFrames_;
        UpdatePlayer(input);
    }
    UpdateFallingFloorHint(deltaTime);
    if(cursorObject_ && mode_==Mode::Editor) {
        Placement preview{};
        preview.itemId = selectedItemId_;
        preview.position = cursorPosition_;
        preview.rotation = cursorRotation_;
        preview.scale = cursorScale_;
        ApplyPlacementVisualTransform(cursorObject_.get(), preview, cursorPosition_);
        cursorObject_->Update();
    }
    if(cursorFrameObject_ && mode_==Mode::Editor){
        cursorFrameObject_->SetPosition(cursorPosition_);
        cursorFrameObject_->SetRotation({0,0,0});
        cursorFrameObject_->SetScale({1.04f,1.04f,1.04f});
        cursorFrameObject_->Update();
    }

#ifdef PLAYER_RELEASE
    if (!titleAmbientBlocks_.empty() && mode_ == Mode::GamePlay &&
        gameFlowState_ == GameFlowState::Title) {
        titleAmbientBlockTimer_ += deltaTime;
        Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
        if (camera) {
            const Vector3& cameraPosition = camera->GetTranslate();
            for (size_t i = 0; i < titleAmbientBlocks_.size(); ++i) {
                auto& block = titleAmbientBlocks_[i];
                if (!block.object) continue;

                const float transitionProgress = startTransitionActive_
                    ? std::clamp(startTransitionTimer_ / kStartTransitionBuildDuration, 0.0f, 1.0f)
                    : std::clamp(titleGateTransition_ / kPrismSwitchTime, 0.0f, 1.0f);
                const float time = titleAmbientBlockTimer_ * block.speed + block.phase;
                const float direction = block.baseOffset.x < 0.0f ? -1.0f : 1.0f;
                const Vector3 position{
                    cameraPosition.x + block.baseOffset.x + std::sin(time * 0.7f) * 0.36f +
                        direction * transitionProgress * 7.5f,
                    cameraPosition.y + block.baseOffset.y + std::sin(time) * 0.42f,
                    cameraPosition.z + block.baseOffset.z + transitionProgress * 4.0f
                };
                const float wave = 0.5f + 0.5f * std::sin(time * 2.2f);
                const float sparkle = std::pow(wave, 7.0f);
                const float fade = 1.0f - transitionProgress * 0.85f;
                const float scale = block.scale * (0.90f + 0.35f * sparkle);
                block.object->SetPosition(position);
                block.object->SetScale({scale, scale, scale});
                Vector4 transitionColor = block.color;
                transitionColor.w = (0.36f + 0.46f * sparkle) * fade;
                block.object->SetColor(transitionColor);
                block.object->Update();

                // 小球の表面に小さな白い反射を置く。粒ごとに異なる位相で一瞬だけ強く光る。
                const float glintSize = scale * (0.16f + 0.16f * sparkle);
                block.highlight->SetPosition({position.x - scale * 0.34f,
                    position.y + scale * 0.32f, position.z - scale * 0.91f});
                block.highlight->SetScale({glintSize, glintSize, glintSize});
                block.highlight->SetColor({0.94f, 0.98f, 1.0f, (0.26f + 0.72f * sparkle) * fade});
                block.highlight->Update();
            }
        }
    } else {
        titleAmbientBlockTimer_ = 0.0f;
    }
#endif

    if (!titleLetterObjects_.empty() && mode_ == Mode::GamePlay &&
        gameFlowState_ == GameFlowState::Title) {
        titleLetterAnimationTimer_ += deltaTime;
        Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
        if (camera) {
            const Vector3& cameraPosition = camera->GetTranslate();
            constexpr float targetOffsets[] = {
                -6.564614f, -5.441343f, -4.619050f, -3.851377f,
                -2.676099f, -0.524542f,  0.656207f,  1.864047f,
                 2.959787f,  4.167627f,  5.438631f,  6.567530f
            };
            constexpr float letterDelay = 0.08f;
            constexpr float letterDuration = 0.90f;

#ifdef PLAYER_RELEASE
            // タイトル画面を展示用に繰り返すRelease版では、最後の文字が整列した後も
            // すぐに巻き戻さず、完成したロゴを確認できる時間を設けてから再演する。
            constexpr float completedTitleHoldDuration = 2.5f;
            const float titleAnimationDuration = letterDuration +
                static_cast<float>(titleLetterObjects_.size() - 1) * letterDelay;
            if (titleLetterAnimationTimer_ >=
                titleAnimationDuration + completedTitleHoldDuration) {
                titleLetterAnimationTimer_ = 0.0f;
            }
#endif

            for (size_t i = 0; i < titleLetterObjects_.size(); ++i) {
                auto& letter = titleLetterObjects_[i];
                if (!letter) continue;

                // 文字ごとに開始時刻をずらし、左から順番に飛び込んでくる流れを作る。
                const float localTime = titleLetterAnimationTimer_ - static_cast<float>(i) * letterDelay;
                const float progress = std::clamp(localTime / letterDuration, 0.0f, 1.0f);
                // 終点付近でゆっくり止まるイーズアウトにし、文字が整列する瞬間を見やすくする。
                const float inverse = 1.0f - progress;
                const float eased = 1.0f - inverse * inverse * inverse;
                const float remaining = 1.0f - eased;
                const float direction = (i % 2 == 0) ? 1.0f : -1.0f;
                float bounce = 0.0f;
                float storageProgress = 0.0f;
                if (startTransitionActive_) {
                    const float bounceProgress = std::clamp(
                        startTransitionTimer_ / kTitleBounceDuration, 0.0f, 1.0f);
                    // 最初にタイトル全体を一度だけ手前へ弾ませ、決定の手応えを作る。
                    bounce = std::sin(bounceProgress * kPi);
                    const float storageBegin = kTitleStorageStart +
                        GetTitleStorageOrder(i, titleLetterObjects_.size()) * kTitleStorageDelay;
                    storageProgress = std::clamp(
                        (startTransitionTimer_ - storageBegin) / kTitleStorageDuration,
                        0.0f, 1.0f);
                }
                const float storageEase = storageProgress * storageProgress *
                    (3.0f - 2.0f * storageProgress);

                letter->SetPosition({
                    cameraPosition.x + targetOffsets[i],
                    cameraPosition.y + 2.2f + direction * remaining * 1.1f,
                    // カメラ奥から最終位置へ近づけ、遠近感でも文字を小さく見せる。
                    // 決定後は左右端から順に奥へ収納し、壁の材料になる流れを作る。
                    cameraPosition.z + 22.0f + remaining * 24.0f - bounce * 1.35f +
                        storageEase * 18.0f
                });
                letter->SetRotation({
                    kPi * 0.5f + direction * remaining * kPi * 2.0f,
                    remaining * kPi * 1.5f + storageEase * kPi,
                    direction * remaining * kPi + direction * storageEase * kPi * 0.35f
                });
                const float storageScale = (1.0f + bounce * 0.12f) *
                    (1.0f - storageEase * 0.94f);
                letter->SetScale({-storageScale, storageScale, storageScale});
                // 青みを含んだ白に統一し、紫の背景から輪郭を浮かせる。
                // 飛来中だけ少しシアンを強め、整列すると落ち着いた白へ戻す。
                letter->SetColor({
                    0.90f+eased*0.08f,
                    0.96f+eased*0.03f,
                    1.00f,
                    1.00f - storageEase});
                letter->Update();
            }
        }
    } else if (gameFlowState_ != GameFlowState::Title) {
        titleLetterAnimationTimer_ = 0.0f;
    }

    if (titlePromptObject_ && mode_ == Mode::GamePlay &&
        gameFlowState_ == GameFlowState::Title) {
        titlePromptBlinkTimer_ += deltaTime;
        Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
        if (camera) {
            const Vector3& cameraPosition = camera->GetTranslate();
            constexpr float depth = 21.8f;
            const float halfHeight = std::tan(camera->GetFovY() * 0.5f) * depth;
            const float viewWidth = 2.0f * halfHeight * camera->GetAspectRatio();
            const float meshHeight = (std::max)(titlePromptZRange_.y - titlePromptZRange_.x, 0.001f);
            const float scale = (std::min)(halfHeight * 0.148f / meshHeight, viewWidth * 0.43f / 6.2f);
            const float bob = std::sin(titlePromptBlinkTimer_ * (2.0f * kPi / 2.2f)) * 0.10f;
            PlaceGuideLabel(*titlePromptObject_, titlePromptZRange_,
                {cameraPosition.x, cameraPosition.y - halfHeight * 0.60f + bob, cameraPosition.z + depth},
                meshHeight * scale, scale, scale);

            // 約1.6秒周期で明暗を滑らかに往復させる。
            // 側面の奥行きも見えるよう、明滅で文字を暗くしすぎない。
            constexpr float blinkCycleSeconds = 1.6f;
            const float wave = 0.5f + 0.5f * std::sin(
                titlePromptBlinkTimer_ * (2.0f * kPi / blinkCycleSeconds)
            );
            const float transitionFade = startTransitionActive_
                ? 1.0f - std::clamp(
                    startTransitionTimer_ / (kStartTransitionBuildDuration * 0.56f),
                    0.0f,
                    1.0f)
                : 1.0f;
            const float alpha = (0.48f + wave * 0.52f) * transitionFade;
            // 入力案内はタイトルより一段鮮やかなシアンにし、視線の優先順位を作る。
            titlePromptObject_->SetColor({0.56f, 0.94f, 1.0f, alpha});
            titlePromptObject_->Update();
        }
    } else {
        titlePromptBlinkTimer_ = 0.0f;
    }

    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Controls && controlsScreenObject_) {
        if (const Camera* camera = object3dCommon_->GetDefaultCamera()) {
            constexpr float depth = 21.0f;
            const float halfHeight = std::tan(camera->GetFovY() * 0.5f) * depth;
            const float halfWidth = halfHeight * camera->GetAspectRatio();
            const float scale = (std::min)(halfHeight / 4.1f, halfWidth / 6.0f);
            const auto& position = camera->GetTranslate();
            controlsScreenObject_->SetPosition({position.x, position.y, position.z + depth});
            controlsScreenObject_->SetRotation({kPi * 0.5f, 0.0f, 0.0f});
            controlsScreenObject_->SetScale({-scale, scale, scale});
            controlsScreenObject_->Update();
        }
    }

    if (stageSelectStage1Object_ && stageSelectStage2Object_ &&
        mode_ == Mode::GamePlay &&
        gameFlowState_ == GameFlowState::StageSelect) {
        Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
        if (camera) {
            const Vector3& cameraPosition = camera->GetTranslate();
            const bool stage1Selected = selectedReleaseStage_ == 0;
            stageSelectPulseTimer_ += deltaTime;
            const float glowPulse = 0.5f + 0.5f * std::sin(stageSelectPulseTimer_ * 4.0f);
            const float selectedScale = 1.10f + glowPulse * 0.06f;
            const Vector4 selectedColor{
                1.0f,
                0.68f + glowPulse * 0.18f,
                0.08f,
                1.0f
            };
            const Vector4 idleColor{0.52f, 0.59f, 0.68f, 0.78f};

            auto updateLabel = [&](Object3d* object, float offsetX, bool selected, bool locked = false) {
                if (!object) return;
                object->SetPosition({
                    cameraPosition.x + offsetX,
                    cameraPosition.y + 0.35f,
                    cameraPosition.z + 21.65f
                });
                object->SetRotation({kPi * 0.5f, 0.0f, 0.0f});
                const float emphasis = selected ? selectedScale : 0.94f;
                object->SetScale({-emphasis, emphasis, emphasis});
                object->SetColor(locked ? Vector4{0.32f, 0.38f, 0.49f, 0.72f}
                    : (selected ? selectedColor : idleColor));
                object->Update();
            };
            updateLabel(stageSelectStage1Object_.get(), -3.55f, stage1Selected);
            updateLabel(stageSelectStage2Object_.get(), 3.55f, !stage1Selected,
                !stageTwoUnlocked_ || stageTwoUnlockTime_ > 0.72f);
            UpdateStageLockVisual(cameraPosition);
        }
    } else {
        stageSelectPulseTimer_ = 0.0f;
    }

    if (pauseRestartObject_ && pauseBackToSelectObject_ &&
        mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Pause) {
        Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
        if (camera) {
            pauseMenuPulseTimer_ += deltaTime;
            const float pulse = 0.5f + 0.5f * std::sin(pauseMenuPulseTimer_ * 4.0f);
            const Vector3& cameraPosition = camera->GetTranslate();
            const Vector4 selectedColor{1.0f, 0.70f + pulse * 0.18f, 0.08f, 1.0f};
            const Vector4 idleColor{0.55f, 0.63f, 0.72f, 0.82f};
            auto updatePauseLabel = [&](Object3d* object, float offsetY, bool selected) {
                object->SetPosition({
                    cameraPosition.x,
                    cameraPosition.y + offsetY,
                    cameraPosition.z + 21.4f
                });
                object->SetRotation({kPi * 0.5f, 0.0f, 0.0f});
                const float scale = selected ? 1.05f + pulse * 0.06f : 0.90f;
                object->SetScale({-scale, scale, scale});
                object->SetColor(selected ? selectedColor : idleColor);
                object->Update();
            };
            updatePauseLabel(pauseRestartObject_.get(), 1.15f, selectedPauseOption_ == 0);
            updatePauseLabel(pauseBackToSelectObject_.get(), -1.15f, selectedPauseOption_ == 1);
        }
    } else {
        pauseMenuPulseTimer_ = 0.0f;
    }

    // 画面上部へカメラ追従の3D目標文字を表示する。
    // 鍵付きドアが有効で、まだ鍵を持っていない間だけ「鍵を拾え」を表示し、
    // 鍵取得後または通常ステージでは「ゴールを目指せ」へ段階的に切り替える。
    if (objectivePickupKeyObject_ && objectiveReachGoalObject_ &&
        mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Playing) {
        const bool activeLockedDoor = [&]() {
            for (size_t i = 0; i < placements_.size(); ++i) {
                if (placements_[i].itemId == 9 && IsRuntimePlacementActive(i)) return true;
            }
            return false;
        }();
        const bool showPickupKey = activeLockedDoor && keyCount_ <= 0;
        if (!objectiveStateInitialized_ || objectiveShowsPickupKey_ != showPickupKey) {
            objectiveShowsPickupKey_ = showPickupKey;
            objectiveStateInitialized_ = true;
            objectiveTransitionTimer_ = 0.0f;
        } else {
            objectiveTransitionTimer_ += deltaTime;
        }

        Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
        if (camera) {
            Object3d* objective = showPickupKey
                ? objectivePickupKeyObject_.get()
                : objectiveReachGoalObject_.get();
            const Vector3& cameraPosition = camera->GetTranslate();
            const float appear = std::clamp(objectiveTransitionTimer_ / 0.34f, 0.0f, 1.0f);
            const float eased = 1.0f - std::pow(1.0f - appear, 3.0f);
            const float pulse = 0.5f + 0.5f * std::sin(runtimeTime_ * 3.2f);
            constexpr float baseDepth = 21.35f;
            const float depth = baseDepth + (1.0f - eased) * 2.2f;
            const float halfHeight = std::tan(camera->GetFovY() * 0.5f) * depth;
            const float viewWidth = 2.0f * halfHeight * camera->GetAspectRatio();
            const Vector2& range = showPickupKey ? objectivePickupKeyZRange_ : objectiveReachGoalZRange_;
            const float localHeight = (std::max)(range.y - range.x, 0.001f);
            // 文字モデルの幅と側面の張り出しを制限し、縦横比は変えない。
            const float baseScale = (std::min)(halfHeight * 0.125f / localHeight, viewWidth * 0.52f / 6.2f);
            const float scale = baseScale * (0.76f + eased * 0.24f) * (1.0f + pulse * 0.015f);
            PlaceGuideLabel(*objective, range,
                {cameraPosition.x, cameraPosition.y + halfHeight * (0.77f + (1.0f - eased) * 0.05f),
                    cameraPosition.z + depth},
                localHeight * scale, scale, scale);
            objective->SetColor(showPickupKey
                ? Vector4{1.0f, 0.80f + pulse * 0.08f, 0.32f, eased}
                : Vector4{0.52f, 0.91f + pulse * 0.07f, 1.0f, eased});
            objective->Update();
        }
    } else {
        objectiveStateInitialized_ = false;
        objectiveTransitionTimer_ = 0.0f;
    }

    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::GimmickGuide &&
        gimmickGuideIconObjects_.size() == kGuideEntryCount && gimmickGuideThumbnailObjects_.size() == kGuideEntryCount &&
        gimmickGuideTextObjects_.size() == kGuideEntryCount && gimmickGuideCategoryObjects_.size() >= 6) {
        Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
        if (camera) {
            const Vector3& cameraPosition = camera->GetTranslate();
            // 全ステージ共通の実装ギミック図鑑。カテゴリ順に並べる。
            constexpr float headerDepth = 21.25f;
            const float halfHeight = std::tan(camera->GetFovY() * 0.5f) * headerDepth;
            const float viewWidth = 2.0f * halfHeight * camera->GetAspectRatio();
            const size_t stageHeader = 1 + static_cast<size_t>(std::clamp(selectedReleaseStage_, 0, 1));
            const auto placeHeader = [&](size_t index, size_t outline, float screenY,
                float heightRatio, float widthRatio, const Vector4& color) {
                auto& header = gimmickGuideHeaderObjects_[index];
                if (!header || !header->GetModel()) return;
                const Vector2& range = gimmickGuideHeaderZRanges_[index];
                const float localHeight = range.y - range.x;
                if (localHeight <= 0.001f) return;
                // 4.60幅の字面と側面の張り出しを含めて収め、縦横に同じ倍率を使う。
                const float scale = (std::min)(halfHeight * heightRatio / localHeight,
                    viewWidth * widthRatio / 4.72f);
                PlaceGuideLabel(*header, range,
                    {cameraPosition.x, cameraPosition.y + halfHeight * screenY,
                        cameraPosition.z + headerDepth}, localHeight * scale, scale, scale);
                header->SetColor(color);
                header->Update();
                UpdateGimmickGuideTextOutline(outline, *header, localHeight * scale * 0.022f);
            };
            placeHeader(0, kGuideHeaderOutlineSlot, 0.85f, 0.11f, 0.64f, {0.94f, 0.98f, 1.0f, 1.0f});
            placeHeader(stageHeader, kGuideStageOutlineSlot, 0.70f, 0.064f, 0.46f, {0.55f, 0.93f, 1.0f, 1.0f});
            // 足場 / 移動 / アイテム / 仕掛け / 敵2種 / 進行2種
            const std::vector<int> visibleCategories = GetVisibleGimmickGuideCategories();
            if (std::find(visibleCategories.begin(), visibleCategories.end(),
                    selectedGimmickGuideCategory_) == visibleCategories.end()) {
                selectedGimmickGuideCategory_ = visibleCategories.front();
            }
            const std::vector<int> categoryEntries =
                GetGimmickGuideEntriesForCategory(selectedGimmickGuideCategory_);
            if (std::find(categoryEntries.begin(), categoryEntries.end(),
                    selectedGimmickGuideEntry_) == categoryEntries.end()) {
                selectedGimmickGuideEntry_ = categoryEntries.front();
            }
            const int itemCount = static_cast<int>(categoryEntries.size());
            const size_t selectedIndex = static_cast<size_t>(selectedGimmickGuideEntry_);

            // 読み込んだステージで使われているカテゴリだけを表示する。
            const float categorySpacing = visibleCategories.size() <= 4 ? 2.55f : 1.95f;
            for (size_t categorySlot = 0; categorySlot < visibleCategories.size(); ++categorySlot) {
                const int categoryIndex = visibleCategories[categorySlot];
                auto& category = gimmickGuideCategoryObjects_[static_cast<size_t>(categoryIndex)];
                const float centeredVisibleSlot = static_cast<float>(categorySlot) -
                    static_cast<float>(visibleCategories.size() - 1) * 0.5f;
                const bool selectedCategory = categoryIndex == selectedGimmickGuideCategory_;
                const float categoryScale = selectedCategory ? 0.88f : 0.60f;
                PlaceGuideLabel(*category, gimmickGuideCategoryZRanges_[static_cast<size_t>(categoryIndex)],
                    {cameraPosition.x + centeredVisibleSlot * categorySpacing,
                        cameraPosition.y + 2.82f, cameraPosition.z + 21.25f},
                    selectedCategory ? 0.60f : 0.42f, categoryScale * 2.65f, categoryScale);
                category->SetColor(selectedCategory
                    ? Vector4{1.0f, 0.80f, 0.22f, 1.0f}
                    : Vector4{0.34f, 0.78f, 0.88f, 0.82f});
                category->Update();
                UpdateGimmickGuideTextOutline(static_cast<size_t>(categoryIndex), *category, 0.027f);
            }

            const auto makeDisplayPlacement = [&](size_t index) {
                Placement displayPlacement{};
                displayPlacement.itemId = kGuideEntries[index].itemId;
                if (const ItemDefinition* definition = FindItem(displayPlacement.itemId)) {
                    displayPlacement.scale = definition->defaultScale;
                }
                for (const Placement& placement : placements_) {
                    if (placement.itemId == displayPlacement.itemId) {
                        displayPlacement.rotation = placement.rotation;
                        displayPlacement.scale = placement.scale;
                        displayPlacement.variant = placement.variant;
                        break;
                    }
                }
                return displayPlacement;
            };

            // 選択中のモデルを左側へ大きく表示する。回転は実際のステージ配置を維持する。
            const Placement selectedPlacement = makeDisplayPlacement(selectedIndex);
            const auto applyGuideTransform = [&](Object3d& object, const Placement& placement,
                const Vector3& base, float multiplier, float pulse, const std::optional<GuideTransform>& custom) {
                if (custom) {
                    object.SetPosition({base.x + custom->offset.x * pulse,
                        base.y + custom->offset.y * pulse, base.z + custom->offset.z * pulse});
                    object.SetRotation(custom->rotation);
                    object.SetScale({custom->scale.x * pulse, custom->scale.y * pulse, custom->scale.z * pulse});
                } else {
                    object.SetPosition(GetPlacementModelPosition(placement, base));
                    object.SetRotation(GetPlacementModelRotation(placement));
                    const Vector3 scale = GetPlacementModelScale(placement);
                    const float factor = multiplier * pulse;
                    object.SetScale({scale.x * factor, scale.y * factor, scale.z * factor});
                }
            };
            auto& preview = gimmickGuideIconObjects_[selectedIndex];
            const Vector3 previewBase{cameraPosition.x - 3.55f,
                cameraPosition.y + 0.58f, cameraPosition.z + 20.65f};
            const auto& previewEntry = kGuideEntries[selectedIndex];
            applyGuideTransform(*preview, selectedPlacement, previewBase,
                previewEntry.previewScale, 1.0f, previewEntry.previewOverride);
            const ItemDefinition* selectedDefinition = FindItem(selectedPlacement.itemId);
            preview->SetColor(selectedDefinition ? selectedDefinition->color : Vector4{1, 1, 1, 1});
            preview->Update();

            // 右側は1件だけを十分な大きさで表示し、長い日本語の縮小による潰れを防ぐ。
            auto& name = gimmickGuideTextObjects_[selectedIndex];
            PlaceGuideLabel(*name, gimmickGuideTextZRanges_[selectedIndex],
                {cameraPosition.x + 2.25f, cameraPosition.y + 1.18f, cameraPosition.z + 21.25f},
                0.96f, 1.52f * 2.65f, 1.52f);
            name->SetColor({0.38f, 0.96f, 1.0f, 1.0f});
            name->Update();
            UpdateGimmickGuideTextOutline(kGuideNameOutlineSlot, *name, 0.040f);

            // 下部には現在カテゴリ内の種類だけを表示する。
            // 現在は最大2種類だが、将来5種類まで横へ拡張できる配置計算にする。
            for (int slot = 0; slot < itemCount; ++slot) {
                const size_t index = static_cast<size_t>(categoryEntries[slot]);
                const Placement placement = makeDisplayPlacement(index);
                auto& thumbnail = gimmickGuideThumbnailObjects_[index];
                const float thumbnailX = (static_cast<float>(slot) -
                    static_cast<float>(itemCount - 1) * 0.5f) * 2.35f;
                const Vector3 thumbnailBase{cameraPosition.x + thumbnailX,
                    cameraPosition.y - 2.48f, cameraPosition.z + 20.75f};
                const bool selectedThumbnail = static_cast<int>(index) == selectedGimmickGuideEntry_;
                const float selectedPulse = selectedThumbnail
                    ? 1.10f + std::sin(gimmickGuidePulseTimer_ * 4.0f) * 0.05f : 0.86f;
                applyGuideTransform(*thumbnail, placement, thumbnailBase,
                    kGuideEntries[index].thumbnailScale, selectedPulse, kGuideEntries[index].thumbnailOverride);
                const ItemDefinition* definition = FindItem(placement.itemId);
                Vector4 color = definition ? definition->color : Vector4{1, 1, 1, 1};
                if (!selectedThumbnail) {
                    color.x *= 0.62f;
                    color.y *= 0.62f;
                    color.z *= 0.62f;
                }
                thumbnail->SetColor(color);
                thumbnail->Update();
            }
        }
    }

    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Countdown &&
        countdownDigitObjects_.size() >= 3) {
        const float beatDuration = kStartCountdownDuration / 3.0f;
        const int beatIndex = (std::min)(2, static_cast<int>(startCountdownTimer_ / beatDuration));
        const int count = 3 - beatIndex;
        const float beatProgress = std::fmod(startCountdownTimer_, beatDuration) / beatDuration;
        if (countdownImpactBeat_ != beatIndex) {
            countdownImpactBeat_ = beatIndex;
            countdownImpactEmitted_ = false;
        }
        Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
        if (camera) {
            const Vector3& cameraPosition = camera->GetTranslate();
            auto& digit = countdownDigitObjects_[static_cast<size_t>(count - 1)];

            // 1拍を「奥から接近 → 着地 → 静止 → 奥へ収納」に分ける。
            constexpr float arrivalEnd = 0.20f;
            constexpr float impactEnd = 0.42f;
            constexpr float exitStart = 0.85f;
            const auto smoothStep = [](float value) {
                const float t = std::clamp(value, 0.0f, 1.0f);
                return t * t * (3.0f - 2.0f * t);
            };

            float scaleX = 0.52f;
            float scaleY = 0.52f;
            float scaleZ = 0.52f;
            float depthOffset = 0.0f;
            float rotationY = 0.0f;
            float rotationZ = 0.0f;
            const Vector4 steadyColor = count == 1 ? Vector4{1.0f, 0.82f, 0.38f, 1.0f}
                : count == 3 ? Vector4{0.86f, 0.72f, 1.0f, 1.0f}
                : Vector4{0.85f, 0.98f, 1.0f, 1.0f};
            Vector4 digitColor = steadyColor;

            if (beatProgress < arrivalEnd) {
                const float progress = smoothStep(beatProgress / arrivalEnd);
                const float approachScale = 0.27f + 0.25f * progress;
                scaleX = approachScale;
                scaleY = approachScale;
                scaleZ = approachScale;
                depthOffset = 5.5f * (1.0f - progress);
                rotationY = (1.0f - progress) * 0.36f;
                rotationZ = (1.0f - progress) * 0.10f;
                digitColor.w = 0.55f + progress * 0.45f;
            } else if (beatProgress < impactEnd) {
                const float progress = (beatProgress - arrivalEnd) / (impactEnd - arrivalEnd);
                const float bounce = std::sin(progress * kPi) * (1.0f - progress);
                // 着地は均等な弾みで伝え、数字の縦横比は崩さない。
                scaleX = scaleY = scaleZ = 0.52f + bounce * 0.12f;
                digitColor.x += (1.0f - digitColor.x) * bounce;
                digitColor.y += (1.0f - digitColor.y) * bounce;
                digitColor.z += (1.0f - digitColor.z) * bounce;
                if (!countdownImpactEmitted_) {
                    EmitCountdownImpactParticles(count);
                    countdownImpactEmitted_ = true;
                }
            } else if (beatProgress >= exitStart) {
                const float progress = smoothStep(
                    (beatProgress - exitStart) / (1.0f - exitStart));
                const float shrink = 1.0f - 0.22f * progress;
                scaleX = 0.52f * shrink;
                scaleY = 0.52f * shrink;
                scaleZ = 0.52f * shrink;
                depthOffset = 4.5f * progress;
                rotationY = -progress * 0.22f;
                rotationZ = -progress * 0.08f;
                digitColor.w = 1.0f - progress;
            }

            digit->SetPosition({
                cameraPosition.x,
                cameraPosition.y + 0.45f,
                cameraPosition.z + 21.2f + depthOffset
            });
            // Blender生成の数字OBJはX-Y平面が正面で、Z方向が厚み。
            // タイトル文字用のX軸90度回転を流用すると側面しか見えないため、
            // 数字は無回転でカメラへ正面を向け、Blenderとエンジンで逆になる
            // 横方向だけX軸の負スケールで補正する。
            digit->SetRotation({0.0f, rotationY, rotationZ});
            digit->SetScale({-scaleX, scaleY, scaleZ});
            digit->SetColor(digitColor);
            digit->Update();
        }
    }
}

// 処理概要: 決定入力時にPRESS ENTERの周囲へ初動パーティクルを生成する。
// 注意事項: 文字の消滅とは分離し、白・シアン・金色の短い決定演出として扱う。
void StageEditor::EmitTitleStartParticles(bool fromGate) {
    Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
    // 専用の小型ブロックを使い、決定入力を鮮やかに見せる。
    Model* particleModel = ModelManager::Find(
        "Resources/Particles/Action/title_launch.obj"
    );
    if (!camera || !particleModel) {
        return;
    }

    titleStartParticles_.clear();
    const int promptParticleCount = fromGate ? 36 : 24;
    const Vector3& cameraPosition = camera->GetTranslate();
    const Vector3 origin{
        cameraPosition.x + (fromGate ? kTitleGateX : 0.0f),
        cameraPosition.y + (fromGate ? kTitleGateY + 0.17f : -2.95f),
        cameraPosition.z + (fromGate ? kTitleGateZ - 0.40f : 21.5f)
    };
    const Vector4 colors[] = {
        {0.95f, 0.98f, 1.00f, 1.0f},
        {0.15f, 0.88f, 1.00f, 1.0f},
        {1.00f, 0.72f, 0.20f, 1.0f}
    };

    titleStartParticles_.reserve(promptParticleCount);
    for (int i = 0; i < promptParticleCount; ++i) {
        const float angle = (2.0f * kPi * static_cast<float>(i)) /
            static_cast<float>(promptParticleCount);
        const float speed = 2.2f + static_cast<float>((i * 7) % 6) * 0.18f;

        TitleStartParticle particle{};
        particle.object = CreateUnlitObject(particleModel);
        particle.position = origin;
        particle.velocity = {
            std::cos(angle) * speed,
            std::sin(angle) * speed * 0.72f + 0.35f,
            (fromGate ? -1.6f : -0.15f) - static_cast<float>(i % 3) * 0.05f
        };
        particle.color = colors[i % 3];
        particle.lifetime = 0.65f + static_cast<float>(i % 5) * 0.045f;
        particle.baseScale = (fromGate ? 0.13f : 0.08f) + static_cast<float>(i % 4) * 0.025f;
        particle.rotationSpeed = 3.0f + static_cast<float>(i % 7) * 0.55f;
        particle.object->SetPosition(particle.position);
        particle.object->SetScale({
            particle.baseScale,
            particle.baseScale,
            particle.baseScale
        });
        particle.object->SetColor(particle.color);
        particle.object->Update();
        titleStartParticles_.push_back(std::move(particle));
    }
}

// 処理概要: カウント数字が着地した瞬間、周囲へ小型ブロックを飛散させる。
// 注意事項: 1拍につき一度だけ呼び出し、1のときだけ金色を強めてGOへつなげる。
void StageEditor::EmitCountdownImpactParticles(int count) {
    Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
    Model* particleModel = ModelManager::Find(
        "Resources/Particles/Action/countdown_spark.obj"
    );
    if (!camera || !particleModel) return;

    constexpr int particleCount = 6;
    const Vector3& cameraPosition = camera->GetTranslate();
    const Vector3 origin{
        cameraPosition.x,
        cameraPosition.y + 0.45f,
        cameraPosition.z + 21.0f
    };

    for (int i = 0; i < particleCount; ++i) {
        const float angle = (2.0f * kPi * static_cast<float>(i)) /
            static_cast<float>(particleCount) + kPi * 0.08f;
        TitleStartParticle particle{};
        particle.object = CreateUnlitObject(particleModel);
        particle.position = origin;
        particle.velocity = {
            std::cos(angle) * (1.35f + static_cast<float>(i % 2) * 0.25f),
            std::sin(angle) * 1.05f + 0.18f,
            -0.08f - static_cast<float>(i % 3) * 0.035f
        };
        if (count == 1) {
            particle.color = i % 2 == 0
                ? Vector4{1.0f, 0.70f, 0.16f, 1.0f}
                : Vector4{1.0f, 0.94f, 0.66f, 1.0f};
        } else {
            particle.color = i % 2 == 0
                ? Vector4{0.12f, 0.88f, 1.0f, 1.0f}
                : Vector4{0.90f, 0.98f, 1.0f, 1.0f};
        }
        particle.lifetime = 0.42f + static_cast<float>(i % 3) * 0.04f;
        particle.baseScale = 0.065f + static_cast<float>(i % 2) * 0.018f;
        particle.rotationSpeed = 4.2f + static_cast<float>(i) * 0.45f;
        particle.object->SetPosition(particle.position);
        particle.object->SetScale({
            particle.baseScale, particle.baseScale, particle.baseScale});
        particle.object->SetColor(particle.color);
        particle.object->Update();
        titleStartParticles_.push_back(std::move(particle));
    }
}

// 処理概要: 放射したタイトル粒子を広げながら縮小・消滅させる。
// 注意事項: ゲーム状態がタイトルから切り替わっても、寿命までは更新して自然に消す。
void StageEditor::UpdateScreenParticles(float deltaTime) {
    const auto screen = mode_ == Mode::GamePlay ? gameFlowState_ : GameFlowState::Playing;
    const auto cue = std::find_if(std::begin(kScreenParticleCues), std::end(kScreenParticleCues),
        [screen](const ScreenParticleCue& entry) { return entry.screen == screen; });
    const bool hasCue = cue != std::end(kScreenParticleCues);
    if (screen != particleScreen_) {
        if (hasCue) titleStartParticles_.clear();
        particleScreen_ = screen;
        screenParticleTimer_ = 0.0f;
        screenParticleStep_ = 0;
    }
    if (!hasCue || (cue->burstLimit > 0 && screenParticleStep_ >= cue->burstLimit)) return;
    const Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
    if (!camera) return;
    screenParticleTimer_ -= deltaTime;
    if (screenParticleTimer_ > 0.0f) return;
    const Vector3 eye = camera->GetTranslate();
    const float side = screenParticleStep_ % 2 == 0 ? -1.0f : 1.0f;
    const float x = cue->offset.x + cue->horizontalStep *
        static_cast<float>(screenParticleStep_ % cue->horizontalCycle);
    EmitParticleBurst(cue->asset, {eye.x + side * x, eye.y + cue->offset.y, eye.z + cue->offset.z},
        cue->color, cue->count, cue->speed, cue->scale, cue->upwardBias, cue->life);
    screenParticleTimer_ = cue->interval;
    ++screenParticleStep_;
}

void StageEditor::EmitParticleBurst(const char* asset, const Vector3& origin, const Vector4& color, int count,
    float speed, float scale, float upwardBias, float lifetime) {
    Model* model = ModelManager::Find(std::string(kActionParticleDirectory) + "/" + asset);
    if (!object3dCommon_ || !model) return;
    const std::string_view effect(asset);
    const bool dust = effect == "landing_dust.obj";
    const bool jump = effect == "jump_streak.obj";
    const bool checkpoint = effect == "checkpoint_light.obj";
    const bool fallingChip = effect == "floor_chip.obj" && upwardBias < 0.0f;
    const bool streak = effect == "dash_streak.obj" || effect == "spring_streak.obj" || jump || checkpoint;
    const size_t maxParticles = effect == "goal_firework.obj" ? 120 : 64;
    for (int i = 0; i < count && titleStartParticles_.size() < maxParticles; ++i) {
        const float angle = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(count);
        TitleStartParticle particle{};
        particle.object = CreateUnlitObject(model);
        particle.position = origin;
        if (dust || jump) {
            // 足元の一点に粒が重ならないよう、発生時点から左右に並べる。
            const float spread = 2.0f * static_cast<float>(i) / static_cast<float>(count - 1) - 1.0f;
            particle.position.x += spread * (dust ? 0.43f : 0.28f);
            if (jump) particle.position.y += (1.0f - std::abs(spread)) * 0.15f;
        }
        particle.velocity = {std::cos(angle) * speed,
            std::sin(angle) * speed + upwardBias, -0.15f};
        if (fallingChip) {
            particle.position.x += std::cos(angle) * 0.32f;
            particle.velocity.y = upwardBias - std::abs(std::sin(angle)) * speed;
        }
        if (checkpoint) {
            const float lane = static_cast<float>(i % 3 - 1);
            const float row = static_cast<float>(i / 3);
            particle.position.x += lane * 0.23f;
            particle.position.y += row * 0.15f;
            particle.velocity = {lane * speed, upwardBias + row * 0.36f, 0.0f};
        }
        if (dust) {
            // 早い段階で床に埋まらない程度にだけ持ち上げる。
            particle.velocity.y = 0.20f + 0.12f * std::abs(std::sin(angle));
            particle.velocity.x = (i < count / 2 ? -1.0f : 1.0f) *
                speed * (0.65f + 0.15f * static_cast<float>(i % 3));
        }
        particle.color = color;
        if (checkpoint && i % 3 == 1) particle.color = {0.77f, 1.0f, 1.0f, 1.0f};
        if (!dust && !streak && i % 3 == 0) particle.color = {1.0f, 0.96f, 0.86f, 1.0f};
        particle.baseScale = scale * (0.8f + 0.15f * static_cast<float>(i % 3));
        particle.lifetime = lifetime * (0.8f + 0.1f * static_cast<float>(i % 3));
        if (dust || jump) particle.fadeDelay = 0.12f;
        particle.rotationSpeed = streak || dust ? 0.0f : 3.0f + static_cast<float>(i % 5);
        particle.object->SetPosition(particle.position);
        particle.object->SetScale({particle.baseScale, particle.baseScale, particle.baseScale});
        particle.object->SetColor(particle.color);
        particle.object->Update();
        titleStartParticles_.push_back(std::move(particle));
    }
}

void StageEditor::UpdateTitleStartParticles(float deltaTime) {
    for (auto& particle : titleStartParticles_) {
        particle.age += deltaTime;
        particle.velocity.y -= 0.9f * deltaTime;
        particle.position.x += particle.velocity.x * deltaTime;
        particle.position.y += particle.velocity.y * deltaTime;
        particle.position.z += particle.velocity.z * deltaTime;

        const float progress = std::clamp(
            (particle.age - particle.fadeDelay) / (particle.lifetime - particle.fadeDelay),
            0.0f,
            1.0f
        );
        Vector4 color = particle.color;
        color.w = 1.0f - progress;

        particle.object->SetPosition(particle.position);
        const float spin = particle.age * particle.rotationSpeed;
        particle.object->SetRotation({spin, spin * 0.7f, spin * 0.4f});
        const float scale = particle.baseScale * (1.0f - progress * 0.65f);
        particle.object->SetScale({scale, scale, scale});
        particle.object->SetColor(color);
        particle.object->Update();
    }

    std::erase_if(
        titleStartParticles_,
        [](const TitleStartParticle& particle) {
            return particle.age >= particle.lifetime;
        }
    );
}

// 処理概要: ステージ紹介でゴールを映している間、ゴール本体を発光するように強調する。
// 注意事項: 強調区間外では色・大きさ・ライティングを必ず通常値へ戻す。
void StageEditor::UpdateGoalPreviewEffect() {
    const float progress=GetIntroCameraProgress();
    const bool highlight=
        mode_==Mode::GamePlay && gameFlowState_==GameFlowState::IntroCamera &&
        progress>=0.58f && progress<0.70f;
    const float phase=highlight ? (progress-0.58f)/(0.70f-0.58f) : 0.0f;
    const float pulse=highlight ? 0.5f+0.5f*std::sin(phase*kPi*4.0f) : 0.0f;

    if(goalPreviewArrowObject_){
        for(const Placement& placement:placements_){
            if(placement.itemId!=17) continue;
            const Vector3 goalHalfExtents=GetPlacementHalfExtents(placement);
            const float bob=highlight ? std::sin(phase*kPi*4.0f)*0.08f : 0.0f;
            goalPreviewArrowObject_->SetPosition({
                placement.position.x,
                placement.position.y+goalHalfExtents.y+0.72f+bob,
                placement.position.z-0.36f});
            const float arrowScale=highlight ? 0.92f+pulse*0.10f : 0.92f;
            goalPreviewArrowObject_->SetRotation({0.0f,0.0f,0.0f});
            goalPreviewArrowObject_->SetScale({arrowScale,arrowScale,arrowScale});
            goalPreviewArrowObject_->SetColor({1.0f,1.0f,1.0f,1.0f});
            goalPreviewArrowObject_->Update();
            if(goalPreviewLabelObject_){
                goalPreviewLabelObject_->SetPosition({
                    placement.position.x,
                    placement.position.y+goalHalfExtents.y+1.34f+bob,
                    placement.position.z-0.38f});
                goalPreviewLabelObject_->SetRotation({0.0f,0.0f,0.0f});
                const float labelScale=0.94f+pulse*0.08f;
                goalPreviewLabelObject_->SetScale({labelScale,labelScale,labelScale});
                goalPreviewLabelObject_->SetColor({1.0f,1.0f,1.0f,1.0f});
                goalPreviewLabelObject_->Update();
            }
            break;
        }
    }

    for(size_t i=0;i<placements_.size() && i<objects_.size();++i){
        if(placements_[i].itemId!=17 || !objects_[i]) continue;
        Object3d* goal=objects_[i].get();
        const Vector3 visualScale = GetPlacementModelScale(placements_[i]);
        if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Playing &&
            goalReached_ && goalFireworkPlacement_ == i) {
            const float flash = std::clamp(1.0f - goalFireworkTime_ / 0.32f, 0.0f, 1.0f);
            const float scale = 1.0f + flash * 0.17f;
            goal->SetColor({1.0f, 0.90f + flash * 0.10f, 0.58f + flash * 0.42f, 1.0f});
            goal->SetScale({visualScale.x * scale, visualScale.y * scale, visualScale.z * scale});
            goal->SetEnableLighting(false);
            goal->SetEnvironmentCoefficient(0.0f);
        } else if(highlight){
            // ライトの影響を一時的に外して鮮やかな黄色を保ち、わずかな拡縮で発光感を出す。
            const float scale=1.08f+pulse*0.10f;
            goal->SetColor({1.0f,1.0f,0.38f,1.0f});
            goal->SetScale({
                visualScale.x*scale,
                visualScale.y*scale,
                visualScale.z*scale});
            goal->SetEnableLighting(false);
            goal->SetEnvironmentCoefficient(0.0f);
        }else{
            const ItemDefinition* definition=FindItem(17);
            if(definition) goal->SetColor(definition->color);
            goal->SetScale(visualScale);
            goal->SetEnableLighting(true);
            goal->SetEnvironmentCoefficient(environmentCoefficient_);
        }
    }
}

// 処理概要: 更新済みの状態を使用して、担当する表示またはデバッグUIを描画する。
// 注意事項: GPUリソースと描画パイプラインが初期化済みであることを前提とする。
void StageEditor::UpdateStageLockVisual(const Vector3& eye) {
    if (stageTwoUnlocked_ && stageTwoUnlockTime_ <= 0.0f) return;
    const float progress = 1.0f - stageTwoUnlockTime_ / kStageUnlockDuration;
    const bool reveal = stageTwoUnlockTime_ > 0.0f;
    const float split = reveal ? std::clamp((progress - 0.43f) / 0.48f, 0.0f, 1.0f) : 0.0f;
    const float open = reveal ? std::clamp((progress - 0.16f) / 0.27f, 0.0f, 1.0f) : 0.0f;
    const float shake = reveal ? std::sin(progress * 132.0f) * open * (1.0f - split) * 0.055f : 0.0f;
    const float alpha = 1.0f - split;
    for (size_t i = 0; i < stageLockLinks_.size(); ++i) {
        const int slot = static_cast<int>(i % 13) - 6;
        const float slope = i < 13 ? -0.34f : 0.34f;
        const float sign = slot < 0 ? -1.0f : 1.0f;
        const float offset = 0.255f * slot;
        auto& link = stageLockLinks_[i];
        link->SetPosition({eye.x + 3.55f + offset + shake + sign * split * (1.0f + std::abs(slot)*0.12f),
            eye.y + 0.35f + offset*slope + 0.25f*split - 1.8f*split*split,
            eye.z + (i < 13 ? 20.96f : 20.78f)});
        link->SetRotation({(slot % 2 == 0 ? 0.15f : 0.85f) + split * 2.2f,
            split * sign * 2.0f, std::atan(slope) + sign * split * 4.0f});
        link->SetColor({1.0f, 1.0f, 1.0f, alpha});
        link->Update();
    }
    const Vector3 base{eye.x + 3.55f + shake, eye.y + 0.32f - 1.8f*split*split, eye.z + 20.43f};
    if (stageLockBody_) {
        stageLockBody_->SetPosition(base);
        stageLockBody_->SetRotation({0.0f, -0.12f, -0.06f + split * 1.35f});
        stageLockBody_->SetColor({1.0f, 0.96f, 0.90f, alpha});
        stageLockBody_->Update();
    }
    if (stageLockShackle_) {
        stageLockShackle_->SetPosition({base.x + open * 0.16f, base.y + open * 0.20f, base.z + 0.045f});
        stageLockShackle_->SetRotation({0.0f, -0.12f, -0.06f - open * 0.64f + split * 1.35f});
        stageLockShackle_->SetColor({1.0f, 1.0f, 1.0f, alpha});
        stageLockShackle_->Update();
    }
}

void StageEditor::UpdateGimmickGuideTextOutline(size_t slot, Object3d& label, float width) {
    const auto& transform = label.GetTransform();
    for (size_t i = 0; i < kGuideOutlineDirections; ++i) {
        auto& outline = gimmickGuideTextOutlineObjects_[slot * kGuideOutlineDirections + i];
        const float angle = 2.0f * kPi * static_cast<float>(i) / kGuideOutlineDirections;
        if (outline->GetModel() != label.GetModel()) outline->SetModel(label.GetModel());
        outline->SetRotation(transform.rotate);
        // Shift copies behind the face and expand in screen-plane directions, without deforming glyph counters.
        outline->SetScale({transform.scale.x, transform.scale.y * 0.42f, transform.scale.z});
        outline->SetPosition({transform.translate.x + std::cos(angle) * width,
            transform.translate.y + std::sin(angle) * width, transform.translate.z + 0.005f});
        outline->Update();
    }
}

void StageEditor::DrawGimmickGuideText(size_t slot, Object3d& label) {
    for (size_t i = 0; i < kGuideOutlineDirections; ++i) {
        gimmickGuideTextOutlineObjects_[slot * kGuideOutlineDirections + i]->Draw();
    }
    label.Draw();
}

void StageEditor::UpdateTitleDiorama(float deltaTime) {
    if (mode_ != Mode::GamePlay || gameFlowState_ != GameFlowState::Title) {
        titleDioramaTime_ = 0.0f;
        return;
    }
    const Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
    if (!camera || !titleDioramaRunner_ || !titleDioramaGate_ || !titleDioramaJet_) return;
    const Vector3 eye = camera->GetTranslate();
    titleDioramaTime_ = std::fmod(titleDioramaTime_ + deltaTime, 6.0f);
    const bool returning = titleDioramaTime_ >= 3.0f;
    const float direction = returning ? -1.0f : 1.0f;
    const float t = titleDioramaTime_ - (returning ? 3.0f : 0.0f);
    const float board = std::clamp((t - 0.20f) / 0.85f, 0.0f, 1.0f);
    const float arc = std::clamp((t - 1.05f) / 0.68f, 0.0f, 1.0f);
    const float exit = std::clamp((t - 1.73f) / 0.92f, 0.0f, 1.0f);
    const bool airborne = t >= 1.05f && t < 1.73f;
    const bool walking = (board > 0.0f && board < 1.0f) || (exit > 0.0f && exit < 1.0f);
    const float runnerX = direction * (-4.0f + 2.53f*board + 2.94f*arc + 2.53f*exit);
    const float jumpY = 0.98f * 4.0f * arc * (1.0f - arc);
    const float fade = startTransitionActive_
        ? 1.0f - std::clamp(startTransitionTimer_ / 0.55f, 0.0f, 1.0f) : 1.0f;
    for (size_t i = 0; i < titleDioramaTiles_.size(); ++i) {
        const float side = i < 5 ? -1.0f : 1.0f;
        const float offset = 1.33f + static_cast<float>(i % 5) * 0.90f;
        auto& tile = titleDioramaTiles_[i];
        tile->SetPosition({eye.x + side*offset, eye.y - 1.39f, eye.z + 22.6f});
        tile->SetScale({0.45f, 0.78f, 1.35f});
        const float landing = side == direction ? std::clamp(1.0f - (t-1.73f) / 0.26f, 0.0f, 1.0f) : 0.0f;
        const float flash = t >= 1.73f && i%5 < 2 ? landing : 0.0f;
        tile->SetColor({0.63f + flash*0.35f, 0.87f + flash*0.13f, 1.0f, fade});
        tile->Update();
    }
    const Vector3 gatePosition{eye.x + kTitleGateX, eye.y + kTitleGateY, eye.z + kTitleGateZ};
    const Vector3 gateScale{1.25f, 1.1f, 0.92f};
    titleDioramaGate_->SetPosition(gatePosition);
    titleDioramaGate_->SetScale(gateScale);
    titleDioramaGate_->SetColor({0.88f, 0.96f, 1.0f, fade});
    titleDioramaGate_->Update();
    if (titleDioramaDoor_) {
        const float tOpen = std::clamp(titleGateTransition_ / 0.40f, 0.0f, 1.0f);
        const float opening = tOpen * tOpen * (3.0f - 2.0f * tOpen);
        titleDioramaDoor_->SetPosition({gatePosition.x + 0.29f * gateScale.x,
            gatePosition.y, gatePosition.z - 0.24f * gateScale.z});
        titleDioramaDoor_->SetScale(gateScale);
        titleDioramaDoor_->SetRotation({0.0f, opening * 1.58f, 0.0f});
        titleDioramaDoor_->SetColor({0.88f, 0.96f, 1.0f, fade});
        titleDioramaDoor_->Update();
    }

    Model* pose = playerIdleModel_;
    if (airborne) pose = arc < 0.32f ? playerJumpBoostModel_ : (arc < 0.63f ? playerJumpMidModel_ : playerFallModel_);
    else if (t >= 1.73f && t < 1.83f) pose = playerLandModel_;
    else if (walking) {
        const int frame = static_cast<int>(std::abs(runnerX) * 10.0f) % kPlayerWalkPoseCount;
        pose = playerWalkModels_[returning ? frame : kPlayerWalkPoseCount - 1 - frame];
    }
    if (pose && pose != titleDioramaRunner_->GetModel()) titleDioramaRunner_->SetModel(pose);
    const float runnerY = eye.y - 0.70f + jumpY;
    titleDioramaRunner_->SetPosition({eye.x + runnerX, runnerY, eye.z + 22.05f});
    titleDioramaRunner_->SetRotation({0.0f, returning ? kPi : 0.0f, airborne ? -direction*0.11f : 0.0f});
    titleDioramaRunner_->SetScale({1.17f, 1.17f, 1.17f});
    titleDioramaRunner_->SetColor({1.0f, 1.0f, 1.0f, fade});
    titleDioramaRunner_->Update();
    titleDioramaJetVisible_ = airborne && arc < 0.32f;
    if (titleDioramaJetVisible_) {
        titleDioramaJet_->SetPosition({eye.x + runnerX - direction*0.62f, runnerY - 0.21f, eye.z + 21.98f});
        titleDioramaJet_->SetRotation({0.0f, 0.0f, kPi - direction * 0.62f});
        titleDioramaJet_->SetScale({0.28f, 0.56f - arc*0.60f, 0.24f});
        titleDioramaJet_->SetColor({0.30f, 0.87f, 1.0f, fade * (1.0f - arc/0.32f)});
        titleDioramaJet_->Update();
    }
}

void StageEditor::Draw3D() {
    if (!active_) {
        return;
    }

    // タイトル画面では、読み込み済みのステージを描画しない。
    // ステージデータ自体はメモリ上に保持しておき、フェード中央で
    // IntroCameraへ切り替わったフレームから描画を開始する。
    const bool drawStageContents = mode_ != Mode::GamePlay ||
        (gameFlowState_ != GameFlowState::Title &&
         gameFlowState_ != GameFlowState::Controls &&
         gameFlowState_ != GameFlowState::StageSelect &&
         gameFlowState_ != GameFlowState::Clear &&
         (gameFlowState_ != GameFlowState::GimmickGuide || gimmickGuideFromPlaying_));

    if (drawStageContents) {
        for (size_t i = 0; i < tileObjects_.size(); ++i) {
            if (!tileObjects_[i]) continue;
            if (mode_ == Mode::GamePlay) {
                if (i < runtimeTileActive_.size() && runtimeTileActive_[i] == 0) continue;
                const int itemId = i < tiles_.size() ? tiles_[i] : 0;
                if ((itemId == 11 && !onOffActive_) || (itemId == 12 && onOffActive_)) continue;
            }
            tileObjects_[i]->Draw();
        }

        for (size_t i = 0; i < objects_.size(); ++i) {
            // Player Start is an editor marker, not a runtime object.
            if (mode_ == Mode::GamePlay &&
                (i >= placements_.size() || placements_[i].itemId == 25 ||
                    (!IsRuntimePlacementActive(i) &&
                        !(placements_[i].itemId == 28 && i < runtimeFallingFloors_.size() &&
                          runtimeFallingFloors_[i] &&
                          runtimeFallingFloors_[i]->GetPhase() == FallingFloorPhase::Restoring)))) continue;
            if (objects_[i]) objects_[i]->Draw();
        }

        if (goalDoorObject_ && goalReached_ && gameFlowState_ == GameFlowState::Playing) {
            goalDoorObject_->Draw();
        }
        if (playerObject_ && mode_ == Mode::GamePlay && !respawnEffectActive_ &&
            (!goalReached_ || goalFireworkTime_ < 1.42f) &&
            gameFlowState_ != GameFlowState::GameOver) {
            playerObject_->Draw();
        }
        const float introProgress=GetIntroCameraProgress();
        if(goalPreviewArrowObject_ && mode_==Mode::GamePlay &&
            gameFlowState_==GameFlowState::IntroCamera &&
            introProgress>=0.58f && introProgress<0.70f){
            goalPreviewArrowObject_->Draw();
            if(goalPreviewLabelObject_) goalPreviewLabelObject_->Draw();
        }
        if (mode_ == Mode::GamePlay && respawnEffectActive_) {
            for (auto& block : respawnEffectBlocks_) {
                if (block.object) block.object->DrawParticle();
            }
        }
    }
    // 配置済みの実体と半透明プレビューを同じ座標へ描画すると、
    // 深度値が競合して一瞬別画像のようにちらつく（Z-fighting）。
    // 既に配置されている場所ではプレビュー本体だけを隠し、
    // この後に描画する外枠カーソルは残して現在位置を確認できるようにする。
    bool cursorOverPlacedItem = false;
    if (mode_ == Mode::Editor) {
        if (IsTileItem(selectedItemId_)) {
            const int gridX = static_cast<int>(
                std::floor(cursorPosition_.x / kTileWorldSize));
            const int gridY = static_cast<int>(
                std::floor(cursorPosition_.y / kTileWorldSize));
            cursorOverPlacedItem = GetTileAt(gridX, gridY) != 0;
        } else {
            cursorOverPlacedItem = FindNearestPlacement(0.25f) >= 0;
        }
    }

    if (cursorObject_ && mode_ == Mode::Editor && !cursorOverPlacedItem) {
        cursorObject_->Draw();
    }
    if(cursorFrameObject_ && mode_==Mode::Editor) cursorFrameObject_->Draw();

    // 背景の球体を先に描画し、タイトル文字の読みやすさを最前面で保つ。
#ifdef PLAYER_RELEASE
    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Title) {
        for (auto& block : titleAmbientBlocks_) {
            if (block.object) block.object->DrawParticle();
            if (block.highlight) block.highlight->DrawParticle();
        }
    }
#endif

    // ゲーム名はタイトル画面だけに表示し、開始後のプレイ画面には残さない。
    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Title) {
        for (size_t i = 0; i < titleLetterObjects_.size(); ++i) {
            auto& letter = titleLetterObjects_[i];
            const float storageEnd = kTitleStorageStart +
                GetTitleStorageOrder(i, titleLetterObjects_.size()) * kTitleStorageDelay +
                kTitleStorageDuration;
            // 収納完了後の極小モデルを描くと黒い点が残るため、完全に描画を止める。
            const bool stored = startTransitionActive_ && startTransitionTimer_ >= storageEnd;
            if (letter && !stored) letter->Draw();
        }
    }
    if (titlePromptObject_ && mode_ == Mode::GamePlay &&
        gameFlowState_ == GameFlowState::Title) {
        if (!startTransitionActive_ || startTransitionTimer_ < 0.55f) {
            for (auto& tile : titleDioramaTiles_) tile->Draw();
            if (titleDioramaGate_) titleDioramaGate_->Draw();
            if (titleDioramaDoor_) titleDioramaDoor_->Draw();
            if (titleDioramaRunner_) titleDioramaRunner_->Draw();
            if (titleDioramaJetVisible_ && titleDioramaJet_) titleDioramaJet_->DrawParticle();
        }
        if (titleGateTransition_ == 0.0f) titlePromptObject_->Draw();
    }
    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Controls && controlsScreenObject_) {
        controlsScreenObject_->Draw();
    }
    if (mode_ == Mode::GamePlay &&
        gameFlowState_ == GameFlowState::StageSelect) {
        if (stageSelectStage1Object_) stageSelectStage1Object_->Draw();
        if (stageSelectStage2Object_) stageSelectStage2Object_->Draw();
        if (!stageTwoUnlocked_ || stageTwoUnlockTime_ > kStageUnlockDuration * 0.09f) {
            for (auto& link : stageLockLinks_) link->Draw();
            if (stageLockShackle_) stageLockShackle_->Draw();
            if (stageLockBody_) stageLockBody_->Draw();
        }
    }
    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Pause) {
        if (pauseRestartObject_) pauseRestartObject_->Draw();
        if (pauseBackToSelectObject_) pauseBackToSelectObject_->Draw();
    }
    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::GimmickGuide &&
        gimmickGuideIconObjects_.size() == kGuideEntryCount && gimmickGuideThumbnailObjects_.size() == kGuideEntryCount &&
        gimmickGuideTextObjects_.size() == kGuideEntryCount && gimmickGuideCategoryObjects_.size() >= 6) {
        const std::vector<int> visibleCategories = GetVisibleGimmickGuideCategories();
        const std::vector<int> categoryEntries =
            GetGimmickGuideEntriesForCategory(selectedGimmickGuideCategory_);
        if (categoryEntries.empty()) return;
        const int itemCount = static_cast<int>(categoryEntries.size());
        const int selectedEntry = std::find(categoryEntries.begin(), categoryEntries.end(),
            selectedGimmickGuideEntry_) != categoryEntries.end()
            ? selectedGimmickGuideEntry_ : categoryEntries.front();
        const size_t selectedIndex = static_cast<size_t>(selectedEntry);

        for (const int visibleCategory : visibleCategories) {
            const size_t categoryIndex = static_cast<size_t>(visibleCategory);
            if (gimmickGuideCategoryObjects_[categoryIndex]) {
                DrawGimmickGuideText(categoryIndex, *gimmickGuideCategoryObjects_[categoryIndex]);
            }
        }
        if (gimmickGuideIconObjects_[selectedIndex]) {
            gimmickGuideIconObjects_[selectedIndex]->Draw();
        }
        const size_t stageHeader = 1 + static_cast<size_t>(std::clamp(selectedReleaseStage_, 0, 1));
        if (auto& header = gimmickGuideHeaderObjects_[0]; header && header->GetModel()) {
            DrawGimmickGuideText(kGuideHeaderOutlineSlot, *header);
        }
        if (auto& header = gimmickGuideHeaderObjects_[stageHeader]; header && header->GetModel()) {
            DrawGimmickGuideText(kGuideStageOutlineSlot, *header);
        }
        if (gimmickGuideTextObjects_[selectedIndex]) {
            DrawGimmickGuideText(kGuideNameOutlineSlot, *gimmickGuideTextObjects_[selectedIndex]);
        }
        for (int slot = 0; slot < itemCount; ++slot) {
            const size_t index = static_cast<size_t>(categoryEntries[slot]);
            if (gimmickGuideThumbnailObjects_[index]) {
                gimmickGuideThumbnailObjects_[index]->Draw();
            }
        }
    }
    if (stagePreviewObject_ && mode_ == Mode::GamePlay &&
        gameFlowState_ == GameFlowState::IntroCamera) {
        stagePreviewObject_->Draw();
    }
    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Clear) {
        clearPresentation_.Draw3D();
    }
    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Playing) {
        if (objectiveShowsPickupKey_) {
            if (objectivePickupKeyObject_) objectivePickupKeyObject_->Draw();
        } else {
            if (objectiveReachGoalObject_) objectiveReachGoalObject_->Draw();
        }
    }
    if (mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Countdown &&
        countdownDigitObjects_.size() >= 3) {
        const float beatDuration = kStartCountdownDuration / 3.0f;
        const int beatIndex = (std::min)(2, static_cast<int>(startCountdownTimer_ / beatDuration));
        const int count = 3 - beatIndex;
        auto& digit = countdownDigitObjects_[static_cast<size_t>(count - 1)];
        if (digit) digit->Draw();
    }
    for (auto& particle : titleStartParticles_) {
        if (particle.object) {
            particle.object->DrawParticle();
        }
    }
}

// 処理概要: 更新済みの状態を使用して、担当する表示またはデバッグUIを描画する。
// 注意事項: GPUリソースと描画パイプラインが初期化済みであることを前提とする。
void StageEditor::Draw() {
#ifdef USE_IMGUI
    if (!active_) {
        return;
    }

    ImGui::SetNextWindowSize({330,720},ImGuiCond_FirstUseEver);
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.20f);
    if (!ImGui::Begin("3Dステージエディタ###3D Stage Editor")) {
        ImGui::End();
        ImGui::PopFont();
        return;
    }
    ImGui::PushTextWrapPos(0.0f);
    DrawModeSwitcher();
    ImGui::Separator();
    if(mode_==Mode::Editor){
        DrawPalette();
        DrawSelectedItemSettings();
        DrawTransformPanel();
        ImGui::Separator();
        if(ImGui::Button("配置する",{-1,36}))PlaceItem();
        if(ImGui::Button("カーソル位置の配置物を削除",{-1,30}))RemoveNearest();
        if(ImGui::Button("Y軸で90度回転",{-1,28}))RotateCursor();
        if(ImGui::Button("元に戻す"))Undo(); ImGui::SameLine(); if(ImGui::Button("やり直す"))Redo();
        DrawFilePanel();
        DrawPlaylistManager();
    }else{
        ImGui::TextWrapped("試遊中は配置カーソルと編集操作が無効になります。配置済みのオブジェクトはそのままです。");
        ImGui::TextWrapped("移動：A/D または 左右キー\nジャンプ：Enter / Space または パッドのA\nはしご：W/S　扉に入る：上キー");
        ImGui::Text("プレイヤーのマス：%d, %d%s",
            static_cast<int>(std::floor(playerPosition_.x / kTileWorldSize)),
            static_cast<int>(std::floor(playerPosition_.y / kTileWorldSize)),
            playerGrounded_ ? "（接地中）" : "");
        ImGui::Text("星：%d　バブル：%d　鍵：%d",collectedStars_,collectedBubbles_,keyCount_);
        if(gameFlowState_==GameFlowState::Title) ImGui::TextColored({0.25f,0.75f,1.0f,1.0f},"タイトル：Enter または パッドのAで開始");
        if(goalReached_) ImGui::TextColored({0.2f,1.0f,0.35f,1.0f},"ステージクリア！");
        ImGui::Text("配置物の数：%d",static_cast<int>(placements_.size()));
    }
    ImGui::Separator(); ImGui::TextWrapped("%s",status_.c_str());
    ImGui::PopTextWrapPos();
    ImGui::End();
    ImGui::PopFont();
#endif
}

// 処理概要: 更新済みの状態を使用して、担当する表示またはデバッグUIを描画する。
// 注意事項: GPUリソースと描画パイプラインが初期化済みであることを前提とする。
void StageEditor::DrawModeSwitcher() {
#ifdef USE_IMGUI
    ImGui::TextUnformatted("操作モード");
    int modeIndex=mode_==Mode::Editor?0:1;
    const char* modeNames[]={"ステージ編集","試遊"};
    if(ImGui::Combo("モード",&modeIndex,modeNames,2))SetMode(modeIndex==0?Mode::Editor:Mode::GamePlay);
    const float availableWidth = ImGui::GetContentRegionAvail().x;
    const float halfWidth = (availableWidth - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    const float minWidth = (std::max)(ImGui::CalcTextSize("編集モード").x,
        ImGui::CalcTextSize("試遊モード").x) + ImGui::GetStyle().FramePadding.x * 2.0f;
    const bool sideBySide = halfWidth >= minWidth;
    const float buttonWidth = sideBySide ? halfWidth : -1.0f;
    ImGui::PushStyleColor(ImGuiCol_Button,mode_==Mode::Editor?ImVec4(.15f,.55f,.9f,1):ImVec4(.18f,.2f,.24f,1));
    if(ImGui::Button("編集モード",{buttonWidth,38}))SetMode(Mode::Editor);
    ImGui::PopStyleColor();
    if (sideBySide) ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button,mode_==Mode::GamePlay?ImVec4(.18f,.7f,.35f,1):ImVec4(.18f,.2f,.24f,1));
    if(ImGui::Button("試遊モード",{buttonWidth,38}))SetMode(Mode::GamePlay);
    ImGui::PopStyleColor();
#endif
}

// 処理概要: 更新済みの状態を使用して、担当する表示またはデバッグUIを描画する。
// 注意事項: GPUリソースと描画パイプラインが初期化済みであることを前提とする。
void StageEditor::DrawPalette() {
#ifdef USE_IMGUI
    const char* categories[] = {
        "基本ブロック",
        "ギミック",
        "敵",
        "システム",
    };
    if(ImGui::BeginTabBar("BlockCategoryTabs", ImGuiTabBarFlags_FittingPolicyScroll)){
        for(int categoryIndex=0;categoryIndex<4;++categoryIndex){
            if(ImGui::BeginTabItem(categories[categoryIndex])){
                category_=static_cast<Category>(categoryIndex);
                const float spacing = ImGui::GetStyle().ItemSpacing.x;
                const float halfWidth = (ImGui::GetContentRegionAvail().x - spacing) * 0.5f;
                const float padding = ImGui::GetStyle().FramePadding.x * 2.0f;
                int column=0;
                for(const auto& item:kItems){
                    if(item.category!=category_)continue;
                    const bool fitsHalf = ImGui::CalcTextSize(item.name).x + padding <= halfWidth;
                    if (fitsHalf && column == 1) ImGui::SameLine();
                    column = fitsHalf ? 1 - column : 0;
                    ImGui::PushID(item.id);
                    const bool selected=selectedItemId_==item.id;
                    if(selected)ImGui::PushStyleColor(ImGuiCol_Button,{0.2f,0.6f,0.2f,1});
                    if(ImGui::Button(item.name,{fitsHalf ? halfWidth : -1.0f,30})){selectedItemId_=item.id;cursorScale_=IsTileItem(item.id)?Vector3{1,1,1}:item.defaultScale;UpdateCursorObject();}
                    if(selected)ImGui::PopStyleColor();
                    ImGui::PopID();
                }
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
#endif
}

// 処理概要: 更新済みの状態を使用して、担当する表示またはデバッグUIを描画する。
// 注意事項: GPUリソースと描画パイプラインが初期化済みであることを前提とする。
void StageEditor::DrawSelectedItemSettings(){
#ifdef USE_IMGUI
    if(selectedItemId_==8&&ImGui::CollapsingHeader("移動床の設定",ImGuiTreeNodeFlags_DefaultOpen))
        ImGui::DragFloat3("移動量",&movingFloorOffset_.x,1.0f,-20.0f,20.0f,"%.0f");
    if(selectedItemId_==18&&ImGui::CollapsingHeader("扉の設定",ImGuiTreeNodeFlags_DefaultOpen)){
        ImGui::SliderInt("扉ID",&selectedDoorId_,1,9,"ID: %d");ImGui::TextWrapped("同じIDの扉同士がつながります。");
    }
    if((selectedItemId_==4||selectedItemId_==5||selectedItemId_==19)&&ImGui::CollapsingHeader("Pスイッチの設定",ImGuiTreeNodeFlags_DefaultOpen))
        ImGui::SliderInt("PスイッチID",&selectedSwitchId_,1,9,"ID: %d");
    if(selectedItemId_==10&&ImGui::CollapsingHeader("時限ブロックの設定",ImGuiTreeNodeFlags_DefaultOpen)){
        ImGui::SliderInt("グループID",&selectedTimedGroupId_,1,9);ImGui::SliderInt("順番ID",&selectedTimedOrderId_,0,9);
    }
    if(selectedItemId_==30&&ImGui::CollapsingHeader("ベルトコンベアの設定",ImGuiTreeNodeFlags_DefaultOpen)){
        if(ImGui::RadioButton("左へ運ぶ",selectedConveyorDirection_<0))selectedConveyorDirection_=-1;
        ImGui::SameLine();
        if(ImGui::RadioButton("右へ運ぶ",selectedConveyorDirection_>0))selectedConveyorDirection_=1;
        ImGui::TextDisabled("乗っている間、プレイヤーを運びます。");
    }
#endif
}

// 処理概要: 更新済みの状態を使用して、担当する表示またはデバッグUIを描画する。
// 注意事項: GPUリソースと描画パイプラインが初期化済みであることを前提とする。
void StageEditor::DrawTransformPanel() {
#ifdef USE_IMGUI
    if(!ImGui::CollapsingHeader("16 × 16 マス配置",ImGuiTreeNodeFlags_DefaultOpen))return;
    const int gridX = static_cast<int>(std::floor(cursorPosition_.x / kTileWorldSize));
    const int gridY = static_cast<int>(std::floor(cursorPosition_.y / kTileWorldSize));
    ImGui::Text("マス座標：%d, %d", gridX, gridY);
    ImGui::Text("ピクセル座標：%d, %d", gridX * kTileSizePixels, gridY * kTileSizePixels);
    ImGui::Checkbox("マス目を表示", &showGrid_);
    if (!IsTileItem(selectedItemId_)) {
        ImGui::DragFloat3("配置物の回転",&cursorRotation_.x,0.01f);
        ImGui::DragFloat3("当たり判定のサイズ",&cursorScale_.x,0.02f,0.02f,100.0f);
        ImGui::TextDisabled("見た目の補正は配置物の種類ごとに設定されています。");
    }
    ImGui::TextDisabled("左クリック／ドラッグ：配置\n右クリック／ドラッグ：削除");
    ImGui::TextDisabled("WASD：カメラ移動\nホイール：ズーム　R：回転");
    if (const Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr) {
        const Vector3& viewAngle = camera->GetRotate();
        constexpr float degreesPerRadian = 180.0f / kPi;
        ImGui::TextDisabled("固定視点：上下 %.1f°／左右 %.1f°",
            viewAngle.x * degreesPerRadian, viewAngle.y * degreesPerRadian);
    }
    ImGui::TextDisabled("Enter：カーソル位置に配置\nCtrl+Z/Y：元に戻す／やり直す");
#endif
}

// 処理概要: 更新済みの状態を使用して、担当する表示またはデバッグUIを描画する。
// 注意事項: GPUリソースと描画パイプラインが初期化済みであることを前提とする。
void StageEditor::DrawGameView(float x,float y,float width,float height) {
#ifdef USE_IMGUI
    if (!active_) {
        gameViewHovered_ = false;
        return;
    }

#ifdef PLAYER_RELEASE
    // Release版はゲーム画像を直接ウィンドウへ表示するため、編集用のItemは存在しない。
    // 前景レイヤーへゲーム演出だけを描き、エディター入力は完全に無効化する。
    gameViewHovered_ = false;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
#else
    gameViewHovered_=ImGui::IsItemHovered();

    // ゲームビュー画像の上で回したホイールは、この画像の操作として扱う。
    // ImGuiに所有権を通知しておくことで、ステージをズームしたい時に
    // 背後のStageEditorメニューまで同時に上下スクロールすることを防ぐ。
    if (gameViewHovered_) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    }

    HandleEditorInput(x, y, width, height);
    ImDrawList* draw=ImGui::GetWindowDrawList();
#endif
    const bool editing=mode_==Mode::Editor;
    if(editing){
        DrawGridOverlay(x, y, width, height);
    } else if (gameFlowState_ == GameFlowState::Title) {
        // 濃紺から赤紫へ薄く色を重ね、天球の階調を残しながら彩度を補強する。
        // 旧仮タイトル文字は、OBJ版「PRISM PASSAGE」と重なるため描画しない。
        draw->AddRectFilledMultiColor(
            {x,y},{x+width,y+height},
            IM_COL32(10,20,72,48),IM_COL32(10,20,72,48),
            IM_COL32(118,35,126,42),IM_COL32(118,35,126,42));
        // Release版は新規ゲームとして製品版ステージを開始するため、
        // 開発確認用のコンティニュー案内をタイトル画面へ表示しない。
#ifdef PLAYER_RELEASE
    } else if (gameFlowState_ == GameFlowState::StageSelect) {
        // タイトルとゲームの間に独立した選択画面を置き、ロード前のステージを明示する。
        draw->AddRectFilledMultiColor(
            {x, y}, {x + width, y + height},
            // 3D見出しより後に描くオーバーレイなので、不透明にしすぎず立体文字を残す。
            IM_COL32(7, 14, 38, 118), IM_COL32(16, 20, 58, 118),
            IM_COL32(35, 18, 67, 132), IM_COL32(8, 14, 35, 132));

        // 投影した3D文字の中心を基準に、金属の鎖と錠を手前へ描く。
        const bool revealing = stageTwoUnlockTime_ > 0.0f;
        const float reveal = 1.0f - stageTwoUnlockTime_ / kStageUnlockDuration;
        const float unit = (std::max)(0.45f, (std::min)(width / 1280.0f, height / 720.0f));
        float cx = x + width * 0.69f;
        float cy = y + height * 0.47f;
        if (const Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr) {
            const Vector3 eye = camera->GetTranslate();
            const Vector4 clip = TransformPoint4({eye.x + 3.55f, eye.y + 0.35f, eye.z + 21.65f, 1.0f},
                camera->GetViewProjectionMatrix());
            if (clip.w > 0.001f) {
                cx = x + (0.5f + 0.5f * clip.x / clip.w) * width;
                cy = y + (0.5f - 0.5f * clip.y / clip.w) * height;
            }
        }
        if (!stageTwoUnlocked_ || revealing) {
            const auto at = [&](float px, float py) { return ImVec2{cx + px*unit, cy + py*unit}; };
            const auto faded = [](float t) { return static_cast<int>(255.0f * (1.0f - t)); };
            if (revealing && reveal >= 0.40f) {
                const float flash = std::clamp((reveal - 0.40f)/0.58f, 0.0f, 1.0f);
                const int shine = faded(flash);
                draw->AddCircle(at(0,0), (20+154*flash)*unit, IM_COL32(255,220,111,shine), 48, (5-3*flash)*unit);
                draw->AddCircle(at(0,0), (10+94*flash)*unit, IM_COL32(133,240,255,shine), 40, 2*unit);
                for (int i = 0; i < 24; ++i) {
                    const float angle = i*(2*kPi/24) + 0.13f;
                    const float radius = 24 + flash*(70 + i%4*21);
                    const float c = std::cos(angle), s = std::sin(angle);
                    draw->AddLine(at(c*radius,s*radius), at(c*(radius+16),s*(radius+16)),
                        i%3 == 0 ? IM_COL32(164,245,255,shine) : IM_COL32(255,220,105,shine), 3*unit);
                }
            }
        }
#endif
    } else if (gameFlowState_ == GameFlowState::GimmickGuide) {
        const std::vector<int> visibleCategories = GetVisibleGimmickGuideCategories();
        if (std::find(visibleCategories.begin(), visibleCategories.end(),
                selectedGimmickGuideCategory_) == visibleCategories.end()) {
            selectedGimmickGuideCategory_ = visibleCategories.front();
        }
        const std::vector<int> categoryEntries =
            GetGimmickGuideEntriesForCategory(selectedGimmickGuideCategory_);
        if (std::find(categoryEntries.begin(), categoryEntries.end(),
                selectedGimmickGuideEntry_) == categoryEntries.end()) {
            selectedGimmickGuideEntry_ = categoryEntries.front();
        }
        const int itemCount = static_cast<int>(categoryEntries.size());
        const auto selectedEntryIt = std::find(categoryEntries.begin(), categoryEntries.end(),
            selectedGimmickGuideEntry_);
        const int selectedLocalEntry = static_cast<int>(
            std::distance(categoryEntries.begin(), selectedEntryIt));

        // 開始前は独立画面、プレイ中はステージを薄く残すポーズオーバーレイにする。
        const int backdropAlpha = gimmickGuideFromPlaying_ ? 105 : 90;
        draw->AddRectFilledMultiColor(
            {x, y}, {x + width, y + height},
            IM_COL32(5, 10, 30, backdropAlpha), IM_COL32(12, 20, 49, backdropAlpha),
            IM_COL32(38, 18, 61, backdropAlpha), IM_COL32(6, 10, 27, backdropAlpha));

        const auto centeredText = [&](const char* text, float centerX, float textY, ImU32 color) {
            const ImVec2 size = ImGui::CalcTextSize(text);
            draw->AddText({centerX - size.x * 0.5f, textY}, color, text);
        };
        const size_t stageHeader = 1 + static_cast<size_t>(std::clamp(selectedReleaseStage_, 0, 1));
        if (!gimmickGuideHeaderObjects_[0] || !gimmickGuideHeaderObjects_[0]->GetModel()) {
            centeredText("GIMMICK GUIDE", x + width * 0.5f, y + height * 0.08f,
                IM_COL32(218, 245, 255, 255));
        }
        if (!gimmickGuideHeaderObjects_[stageHeader] || !gimmickGuideHeaderObjects_[stageHeader]->GetModel()) {
            centeredText(GetReleaseStage(selectedReleaseStage_).guideTitle,
                x + width * 0.5f, y + height * 0.145f, IM_COL32(82, 221, 245, 235));
        }

        // 「カテゴリ」「選択中のモデルと説明」「カテゴリ内の種類」を視線で追えるように
        // 細く半透明な区切り線を置く。3D文字より目立たない色に抑える。
        const ImU32 separatorColor = IM_COL32(76, 198, 222, 138);
        const float contentLeft = x + width * 0.12f;
        const float contentRight = x + width * 0.88f;
        // カテゴリ文字の下端と大型表示の間へ置き、文字の縁へ接触させない。
        const float categorySeparatorY = y + height * 0.280f;
        // サムネイルモデルより上へ置き、モデルの中央を横切らないようにする。
        const float thumbnailSeparatorY = y + height * 0.655f;
        // 本文は背景や3D投影に左右されない画面座標に、左揃えで描く。
        const float panelLeft = x + width * 0.515f;
        const float panelRight = contentRight;
        const float panelTop = y + height * 0.468f;
        const float panelBottom = y + height * 0.625f;
        const float padding = width * 0.014f;
        ImFont* font = ImGui::GetFont();
        const bool japanese = font->IsGlyphInFont(0x5D29);
        const char* detail = kGuideDetails[static_cast<size_t>(selectedGimmickGuideEntry_)][japanese ? 0 : 1];
        float fontSize = (std::min)(height * 0.038f, width * 0.024f);
        const float naturalWidth = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, detail).x;
        if (naturalWidth > 0.0f) {
            fontSize *= (std::min)(1.0f, (panelRight - panelLeft - 2.0f * padding) / naturalWidth);
        }
        draw->AddText(font, fontSize, {panelLeft + padding, (panelTop + panelBottom) * 0.5f - fontSize},
            IM_COL32(243, 248, 255, 255), detail);
        const ImU32 focusColor = IM_COL32(255, 205, 68, 230);
        draw->AddLine({contentLeft, categorySeparatorY},
            {contentRight, categorySeparatorY},
            gimmickGuideCategoryFocused_ ? focusColor : separatorColor, 2.0f);
        draw->AddLine({contentLeft, thumbnailSeparatorY},
            {contentRight, thumbnailSeparatorY},
            gimmickGuideCategoryFocused_ ? separatorColor : focusColor, 2.0f);

        // 下部の3Dサムネイルと対応する選択位置を、細い金色の下線で示す。
        const float thumbnailSpacing = width * 0.18f;
        const float thumbnailCenter = x + width * 0.5f;
        for (int slot = 0; slot < itemCount; ++slot) {
            const float slotX = thumbnailCenter + (static_cast<float>(slot) -
                static_cast<float>(itemCount - 1) * 0.5f) * thumbnailSpacing;
            const bool selected = categoryEntries[slot] == selectedGimmickGuideEntry_;
            draw->AddCircleFilled({slotX, y + height - 116.0f}, selected ? 5.0f : 3.0f,
                selected ? IM_COL32(255, 205, 68, 255) : IM_COL32(92, 135, 155, 185));
            if (selected) {
                draw->AddLine({slotX - 34.0f, y + height - 103.0f},
                    {slotX + 34.0f, y + height - 103.0f}, IM_COL32(255, 205, 68, 255), 3.0f);
            }
        }

        char guidePage[16]{};
        std::snprintf(guidePage, sizeof(guidePage), "%d / %d",
            selectedLocalEntry + 1, itemCount);
        centeredText(guidePage, x + width * 0.5f, y + height - 91.0f,
            IM_COL32(210, 235, 245, 225));
        // キーと動作をひとまとまりにして、下端でも操作をすぐ見分けられるようにする。
        const float footerScale = (std::min)(width / 720.0f, height / 720.0f);
        const float footerWidth = gimmickGuideFromPlaying_ ? 550.0f : 654.0f;
        const float footerLeft = x + (width - footerWidth * footerScale) * 0.5f;
        const float footerTop = y + height - 53.0f * footerScale;
        const auto footerPoint = [&](float u, float v) {
            return ImVec2{footerLeft + u * footerScale, footerTop + v * footerScale};
        };
        const auto key = [&](float u, float keyWidth, const char* label, bool primary = false) {
            draw->AddRectFilled(footerPoint(u, 8), footerPoint(u + keyWidth, 35),
                primary ? IM_COL32(255, 208, 91, 255) : IM_COL32(52, 58, 103, 255),
                4.0f * footerScale);
            const float size = 16.0f * footerScale;
            const float textWidth = font->CalcTextSizeA(size, FLT_MAX, 0.0f, label).x;
            auto pos = footerPoint(u + keyWidth * 0.5f, 13);
            pos.x -= textWidth * 0.5f;
            draw->AddText(font, size, pos,
                primary ? IM_COL32(32, 24, 37, 255) : IM_COL32(244, 247, 255, 255), label);
        };
        const auto action = [&](float u, const char* jp, const char* en) {
            draw->AddText(font, 18.0f * footerScale, footerPoint(u, 12),
                IM_COL32(238, 244, 255, 255), japanese ? jp : en);
        };
        key(14, 26, "Q");
        key(45, 26, "E");
        action(81, "カテゴリ", "Category");
        key(180, 26, "A");
        key(211, 26, "D");
        action(247, "種類", "Type");
        if (gimmickGuideFromPlaying_) {
            key(348, 48, "TAB");
            key(402, 48, "ESC");
            action(462, "閉じる", "Close");
        } else {
            key(348, 67, "ENTER", true);
            action(426, "開始", "Start");
            key(512, 48, "ESC");
            action(571, "戻る", "Back");
        }
    } else if (gameFlowState_ == GameFlowState::Pause) {
        // プレイ画面を残しながら暗くし、3Dメニュー文字へ視線を集める。
        draw->AddRectFilledMultiColor(
            {x, y}, {x + width, y + height},
            IM_COL32(4, 7, 18, 142), IM_COL32(8, 11, 28, 142),
            IM_COL32(19, 10, 31, 154), IM_COL32(5, 7, 18, 154));
    } else if (gameFlowState_ == GameFlowState::Clear) {
        clearPresentation_.DrawOverlay(draw, x, y, width, height);
    } else if (gameFlowState_ == GameFlowState::GameOver) {
        const auto smoothStep=[](float value){
            const float t=std::clamp(value,0.0f,1.0f);
            return t*t*(3.0f-2.0f*t);
        };
        const float exitProgress=gameOverExitActive_
            ? smoothStep(gameOverExitTimer_/kGameOverExitDuration):0.0f;
        const float centerX=x+width*0.5f;
        const float centerY=y+height*0.5f;

        // 大きなブロックが四辺から飛来して画面全体を覆う。
        // 従来の半透明パネルよりプレイ画面との差を強くし、ゲーム終了を一目で伝える。
        constexpr int columns=12;
        constexpr int rows=7;
        const float blockWidth=width/static_cast<float>(columns);
        const float blockHeight=height/static_cast<float>(rows);
        for(int row=0;row<rows;++row){
            for(int column=0;column<columns;++column){
                const int index=row*columns+column;
                const float targetX=x+(static_cast<float>(column)+0.5f)*blockWidth;
                const float targetY=y+(static_cast<float>(row)+0.5f)*blockHeight;
                const float distanceX=std::abs(static_cast<float>(column)-(columns-1)*0.5f);
                const float distanceY=std::abs(static_cast<float>(row)-(rows-1)*0.5f);
                const float delay=(distanceX+distanceY)*0.018f;
                const float localProgress=smoothStep((gameOverTimer_-delay)/0.62f);
                const bool horizontalEdge=distanceX/(columns*0.5f)>distanceY/(rows*0.5f);
                float startX=targetX;
                float startY=targetY;
                if(horizontalEdge) startX=column<columns/2?x-width*0.18f:x+width*1.18f;
                else startY=row<rows/2?y-height*0.22f:y+height*1.22f;
                float blockX=startX+(targetX-startX)*localProgress;
                float blockY=startY+(targetY-startY)*localProgress;
                const float burst=exitProgress*(0.45f+static_cast<float>((index*17)%11)/18.0f);
                blockX+=(targetX-centerX)*burst*2.2f;
                blockY+=(targetY-centerY)*burst*2.2f;
                const int alpha=static_cast<int>(255.0f*localProgress*(1.0f-exitProgress));
                const int shade=18+((row+column)%3)*7;
                const ImU32 fill=(index%9==0)
                    ? IM_COL32(43,42,84,alpha)
                    : IM_COL32(shade,18,45+((index*7)%17),alpha);
                const ImVec2 blockMin{blockX-blockWidth*0.49f,blockY-blockHeight*0.49f};
                const ImVec2 blockMax{blockX+blockWidth*0.49f,blockY+blockHeight*0.49f};
                draw->AddRectFilled(blockMin,blockMax,fill,2.0f);
                draw->AddLine(blockMin,{blockMax.x,blockMin.y},
                    IM_COL32(74,93,132,alpha/2),1.0f);
                draw->AddLine(blockMin,{blockMin.x,blockMax.y},
                    IM_COL32(70,45,100,alpha/2),1.0f);
            }
        }

        // 残機ブロックを順番に落下・消灯させ、0になったことを視覚化する。
        for(int i=0;i<kMaxPlayerLives;++i){
            const float blockProgress=smoothStep((gameOverTimer_-1.02f-i*0.14f)/0.34f);
            const float blockX=centerX-54.0f+static_cast<float>(i)*54.0f;
            const float targetY=centerY+81.0f;
            const float blockY=targetY-(1.0f-blockProgress)*115.0f;
            const int alpha=static_cast<int>(245.0f*blockProgress*(1.0f-exitProgress));
            draw->AddRectFilled({blockX-17.0f,blockY-17.0f},{blockX+17.0f,blockY+17.0f},
                IM_COL32(28,30,48,alpha),3.0f);
            draw->AddRect({blockX-17.0f,blockY-17.0f},{blockX+17.0f,blockY+17.0f},
                IM_COL32(222,70,92,alpha),3.0f,0,2.0f);
            draw->AddLine({blockX-9.0f,blockY-9.0f},{blockX+9.0f,blockY+9.0f},
                IM_COL32(255,91,91,alpha),3.0f);
            draw->AddLine({blockX+9.0f,blockY-9.0f},{blockX-9.0f,blockY+9.0f},
                IM_COL32(255,91,91,alpha),3.0f);
        }

    } else if (gameFlowState_ == GameFlowState::IntroCamera) {
        // STAGE PREVIEWはDraw3D()でBlender製の立体文字として描画する。
    } else if (gameFlowState_ == GameFlowState::Countdown) {
        const float beatDuration = kStartCountdownDuration / 3.0f;
        const int beat = (std::min)(2, static_cast<int>(startCountdownTimer_ / beatDuration));
        const float progress = std::clamp(startCountdownTimer_ / beatDuration - beat, 0.0f, 1.0f);
        const float unit = (std::min)(width, height);
        const ImVec2 center{x + width * 0.5f, y + height * 0.452f};
        const float radius = unit * 0.108f;
        const auto accent = [&](int a) {
            if (beat == 2) return IM_COL32(255, 215, 135, a);
            return beat == 0 ? IM_COL32(179, 140, 255, a) : IM_COL32(110, 222, 255, a);
        };
        const auto outline = [&](float r) {
            return std::array<ImVec2, 4>{{
                {center.x, center.y - r}, {center.x + r * 0.78f, center.y},
                {center.x, center.y + r}, {center.x - r * 0.78f, center.y},
            }};
        };
        // 型抜き遷移と同じ輪郭。中心を塗らず、数字を読みやすいまま残す。
        const auto prism = outline(radius);
        draw->AddQuad(prism[0], prism[1], prism[2], prism[3], accent(100), unit * 0.002f);
        for (size_t i = 0; i < prism.size(); ++i) {
            const float lit = std::clamp(progress * 4.0f - static_cast<float>(i), 0.0f, 1.0f);
            if (lit <= 0.0f) continue;
            const ImVec2& a = prism[i];
            const ImVec2& b = prism[(i + 1) % prism.size()];
            const ImVec2 tip{a.x + (b.x - a.x) * lit, a.y + (b.y - a.y) * lit};
            draw->AddLine(a, tip, accent(62), unit * 0.012f);
            draw->AddLine(a, tip, accent(242), unit * 0.0035f);
            if (lit < 1.0f) {
                const float glint = unit * 0.008f;
                draw->AddQuadFilled({tip.x, tip.y - glint}, {tip.x + glint, tip.y},
                    {tip.x, tip.y + glint}, {tip.x - glint, tip.y}, IM_COL32(241, 246, 255, 255));
            }
        }
        const float impact = std::clamp((progress - 0.20f) / 0.27f, 0.0f, 1.0f);
        if (progress > 0.20f && impact < 1.0f) {
            const auto echo = outline(radius + unit * 0.065f * impact);
            draw->AddQuad(echo[0], echo[1], echo[2], echo[3],
                accent(static_cast<int>(165 * (1.0f - impact))), unit * 0.003f);
            const float spread = 1.0f - (1.0f - impact) * (1.0f - impact);
            const int shardAlpha = static_cast<int>(225.0f * (1.0f - impact));
            for (int i = 0; i < 8; ++i) {
                const float angle = kPi * (i * 0.25f + 0.125f) + beat * 0.14f;
                const float cs = std::cos(angle), sn = std::sin(angle);
                const float dist = radius + unit * (0.016f + 0.075f * spread);
                const ImVec2 tip{center.x + cs * dist, center.y + sn * dist};
                const float length = unit * (0.009f + 0.022f * (1.0f - impact));
                const float half = unit * 0.0035f * (1.0f - impact);
                draw->AddTriangleFilled(tip,
                    {tip.x - cs * length - sn * half, tip.y - sn * length + cs * half},
                    {tip.x - cs * length + sn * half, tip.y - sn * length - cs * half},
                    accent(shardAlpha));
            }
        }
        // 三つのプリズムで、開始まであと何拍かを示す。
        for (int i = 0; i < 3; ++i) {
            const float px = center.x + (i - 1) * unit * 0.029f;
            const float py = center.y + unit * 0.137f;
            const float size = unit * (i == beat ? 0.009f : 0.006f);
            draw->AddQuadFilled({px, py - size}, {px + size, py}, {px, py + size}, {px - size, py},
                i < beat ? IM_COL32(126, 148, 193, 110) : accent(i == beat ? 255 : 145));
        }
    } else if (startGoTimer_ > 0.0f) {
        // 操作解禁と同時にGO!を結晶に載せ、光片が外へ抜ける。
        const float t = 1.0f - std::clamp(startGoTimer_ / kStartGoDuration, 0.0f, 1.0f);
        const float open = 1.0f - (1.0f - t) * (1.0f - t);
        const float alpha = 1.0f - std::clamp((t - 0.35f) / 0.65f, 0.0f, 1.0f);
        const float unit = (std::min)(width, height);
        const ImVec2 center{x + width * 0.5f, y + height * 0.452f - unit * 0.025f * open};
        const float pop = std::sin(std::clamp(t * 3.25f, 0.0f, 1.0f) * kPi);
        const float rx = unit * (0.185f + 0.024f * pop);
        const float ry = unit * (0.116f + 0.018f * pop);
        const ImVec2 top{center.x, center.y - ry}, right{center.x + rx, center.y};
        const ImVec2 bottom{center.x, center.y + ry}, left{center.x - rx, center.y};
        const ImVec2 ridge{center.x + rx * 0.12f, center.y - ry * 0.12f};
        const int faceAlpha = static_cast<int>(212 * alpha);
        draw->AddTriangleFilled(top, right, ridge, IM_COL32(48, 109, 160, faceAlpha));
        draw->AddTriangleFilled(right, bottom, ridge, IM_COL32(32, 55, 123, faceAlpha));
        draw->AddTriangleFilled(bottom, left, ridge, IM_COL32(60, 41, 103, faceAlpha));
        draw->AddTriangleFilled(left, top, ridge, IM_COL32(88, 70, 151, faceAlpha));
        draw->AddQuad(top, right, bottom, left, IM_COL32(160, 246, 255, static_cast<int>(230 * alpha)), unit * 0.004f);
        // 結晶の周囲に、屈折色の小さなプリズムが開いていく。
        for (int i = 0; i < 12; ++i) {
            const float angle = kPi * (i / 6.0f + 0.12f * open);
            const float cs = std::cos(angle), sn = std::sin(angle);
            const float distance = unit * (0.19f + (0.16f + 0.045f * (i % 3)) * open);
            const ImVec2 p{center.x + cs * distance, center.y + sn * distance};
            const float size = unit * 0.014f * (1.0f - 0.55f * open);
            const int a = static_cast<int>(215 * alpha * (1.0f - 0.55f * open));
            const ImU32 tint = i % 3 == 0 ? IM_COL32(203, 148, 255, a)
                : i % 3 == 1 ? IM_COL32(123, 237, 255, a) : IM_COL32(255, 216, 157, a);
            draw->AddQuadFilled({p.x + cs * size, p.y + sn * size},
                {p.x - sn * size * 0.38f, p.y + cs * size * 0.38f},
                {p.x - cs * size, p.y - sn * size},
                {p.x + sn * size * 0.38f, p.y - cs * size * 0.38f}, tint);
        }
        constexpr char go[] = "GO!";
        ImFont* font = ImGui::GetFont();
        const float fontSize = unit * (0.109f + 0.017f * pop);
        const ImVec2 bounds = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, go);
        const ImVec2 pos{center.x - bounds.x * 0.5f, center.y - bounds.y * 0.5f};
        draw->AddText(font, fontSize, {pos.x + unit * 0.004f, pos.y + unit * 0.006f},
            IM_COL32(10, 33, 49, static_cast<int>(230 * alpha)), go);
        draw->AddText(font, fontSize, {pos.x + unit * 0.0017f, pos.y},
            IM_COL32(168, 255, 210, static_cast<int>(255 * alpha)), go);
        draw->AddText(font, fontSize, pos, IM_COL32(168, 255, 210, static_cast<int>(255 * alpha)), go);
    }

    // 操作開始前のカウントダウンからプレイ中まで、残機をブロック3個で表示する。
    // 増減直後のスロットだけ色・揺れ・小片を加え、どこが変わったかを明確にする。
    if (mode_ == Mode::GamePlay &&
        (gameFlowState_ == GameFlowState::Countdown ||
         gameFlowState_ == GameFlowState::Playing)) {
        const ImVec2 lifeHudOrigin{x + width - 204.0f, y + 18.0f};

        const float changeProgress = lifeChangeTimer_ > 0.0f
            ? 1.0f - lifeChangeTimer_ / kLifeChangeDuration
            : 1.0f;
        const float changeAlpha = 1.0f - std::clamp(changeProgress, 0.0f, 1.0f);
        for (int i = 0; i < kMaxPlayerLives; ++i) {
            const bool activeLife = i < playerLives_;
            const bool changing = lifeChangeTimer_ > 0.0f && i == lifeChangedSlot_;
            float shakeX = 0.0f;
            float popScale = 1.0f;
            if (changing) {
                shakeX = lifeChangeAmount_ < 0
                    ? std::sin(changeProgress * kPi * 12.0f) * 4.0f * changeAlpha
                    : 0.0f;
                popScale += std::sin(std::clamp(changeProgress * 1.8f, 0.0f, 1.0f) * kPi) * 0.28f;
            }

            const ImVec2 center{
                lifeHudOrigin.x + 71.0f + static_cast<float>(i) * 37.0f + shakeX,
                lifeHudOrigin.y + 43.0f};
            const float half = 11.0f * popScale;
            ImU32 fill = activeLife
                ? IM_COL32(35, 220, 245, 255)
                : IM_COL32(35, 48, 64, 220);
            ImU32 border = activeLife
                ? IM_COL32(190, 250, 255, 255)
                : IM_COL32(75, 88, 105, 210);
            if (changing) {
                fill = lifeChangeAmount_ > 0
                    ? IM_COL32(255, 194, 55, 255)
                    : IM_COL32(205, 55, 70, static_cast<int>(180.0f * changeAlpha + 50.0f));
                border = lifeChangeAmount_ > 0
                    ? IM_COL32(255, 239, 160, 255)
                    : IM_COL32(255, 145, 150, 255);
            }
            draw->AddRectFilled(
                {center.x - half, center.y - half},
                {center.x + half, center.y + half}, fill, 2.0f);
            draw->AddRect(
                {center.x - half, center.y - half},
                {center.x + half, center.y + half}, border, 2.0f, 0, 2.0f);
            draw->AddLine(
                {center.x - half + 3.0f, center.y - half + 3.0f},
                {center.x + half - 3.0f, center.y - half + 3.0f},
                activeLife ? IM_COL32(220, 255, 255, 210) : IM_COL32(95, 105, 120, 130),
                2.0f);

            if (changing && lifeChangeAmount_ < 0) {
                for (int fragment = 0; fragment < 4; ++fragment) {
                    const float angle = kPi * 0.25f + kPi * 0.5f * static_cast<float>(fragment);
                    const float distance = 13.0f + changeProgress * 15.0f;
                    const ImVec2 fragmentCenter{
                        center.x + std::cos(angle) * distance,
                        center.y + std::sin(angle) * distance};
                    const float fragmentHalf = 2.5f * changeAlpha;
                    draw->AddRectFilled(
                        {fragmentCenter.x - fragmentHalf, fragmentCenter.y - fragmentHalf},
                        {fragmentCenter.x + fragmentHalf, fragmentCenter.y + fragmentHalf},
                        IM_COL32(255, 105, 115, static_cast<int>(changeAlpha * 255.0f)));
                }
            }
        }

        // 鍵付きドアを含むステージだけ、残機の下へ所持鍵を表示する。
        // 未所持時も暗い輪郭を残し、取得後は金色へ切り替えて探索目的と取得結果を示す。
        const bool stageUsesKey = std::any_of(
            placements_.begin(), placements_.end(),
            [](const Placement& placement) { return placement.itemId == 9; });
        if (stageUsesKey) {
            const bool hasKey = keyCount_ > 0;
            const ImVec2 ringCenter{x + width - 72.0f, y + 123.0f};
            const ImU32 keyColor = hasKey
                ? IM_COL32(255, 190, 48, 255)
                : IM_COL32(70, 82, 101, 195);
            const ImU32 keyHighlight = hasKey
                ? IM_COL32(255, 239, 150, 255)
                : IM_COL32(112, 126, 145, 180);
            if (hasKey) {
                const float pulse = 0.5f + 0.5f * std::sin(runtimeTime_ * 4.2f);
                draw->AddCircle(
                    ringCenter, 18.0f + pulse * 3.0f,
                    IM_COL32(255, 190, 48, static_cast<int>(45.0f + pulse * 35.0f)),
                    20, 5.0f);
            }
            draw->AddCircle(ringCenter, 9.0f, keyColor, 16, 5.0f);
            draw->AddLine(
                {ringCenter.x, ringCenter.y + 8.0f},
                {ringCenter.x, ringCenter.y + 30.0f}, keyColor, 6.0f);
            draw->AddLine(
                {ringCenter.x, ringCenter.y + 22.0f},
                {ringCenter.x + 9.0f, ringCenter.y + 22.0f}, keyColor, 5.0f);
            draw->AddLine(
                {ringCenter.x, ringCenter.y + 29.0f},
                {ringCenter.x + 7.0f, ringCenter.y + 29.0f}, keyColor, 5.0f);
            draw->AddCircle(
                {ringCenter.x - 2.0f, ringCenter.y - 2.0f},
                4.5f, keyHighlight, 12, 2.0f);

        }

        // 左下に移動・ジャンプと空中ダッシュの操作キーを表示する。
        // 操作開始から10秒後は邪魔にならない濃度へ落とし、いずれかのキー入力中は
        // UI全体を100%へ戻したうえで、押されているキーだけを強く発光させる。
        const bool movementInputActive =
            movementKeyA_ || movementKeyD_ || movementKeySpace_ ||
            movementKeyShift_ || movementButtonRb_;
        const float movementHudOpacity =
            (movementHudPlayingTime_ < 10.0f || movementInputActive) ? 1.0f : 0.56f;
        const auto hudAlpha = [movementHudOpacity](int alpha) {
            return static_cast<int>(static_cast<float>(alpha) * movementHudOpacity);
        };
        const ImVec2 movementOrigin{x + 18.0f, y + height - 124.0f};

        const auto drawMovementKey = [&](const char* label, const ImVec2& center,
                                         float halfWidth, bool pressed) {
            constexpr float halfHeight = 17.0f;
            const ImVec2 minimum{center.x - halfWidth, center.y - halfHeight};
            const ImVec2 maximum{center.x + halfWidth, center.y + halfHeight};
            if (pressed) {
                draw->AddRect(
                    {minimum.x - 5.0f, minimum.y - 5.0f},
                    {maximum.x + 5.0f, maximum.y + 5.0f},
                    IM_COL32(55, 225, 255, 70), 6.0f, 0, 5.0f);
                draw->AddRectFilled(
                    minimum, maximum, IM_COL32(35, 220, 245, 255), 4.0f);
                draw->AddRect(
                    minimum, maximum, IM_COL32(215, 255, 255, 255), 4.0f, 0, 2.5f);
            } else {
                draw->AddRectFilled(
                    minimum, maximum, IM_COL32(25, 38, 58, hudAlpha(225)), 4.0f);
                draw->AddRect(
                    minimum, maximum, IM_COL32(92, 154, 178, hudAlpha(205)), 4.0f, 0, 1.5f);
            }
            const ImVec2 textSize = ImGui::CalcTextSize(label);
            draw->AddText(
                {center.x - textSize.x * 0.5f, center.y - textSize.y * 0.5f},
                pressed
                    ? IM_COL32(5, 31, 46, 255)
                    : IM_COL32(210, 238, 246, hudAlpha(245)),
                label);
        };

        const float centerX = movementOrigin.x + 68.0f;
        const float topY = movementOrigin.y + 27.0f;
        constexpr float horizontalOffset = 22.0f;
        constexpr float rowStep = 40.0f;
        drawMovementKey("A", {centerX - horizontalOffset, topY}, 17.0f, movementKeyA_);
        drawMovementKey("D", {centerX + horizontalOffset, topY}, 17.0f, movementKeyD_);
        drawMovementKey("SPACE", {centerX, topY + rowStep}, 39.0f, movementKeySpace_);
        const float dashCenterX = centerX + 112.0f;
        constexpr const char* dashLabel = "AIR DASH";
        const ImVec2 dashLabelSize = ImGui::CalcTextSize(dashLabel);
        draw->AddText({dashCenterX - dashLabelSize.x * 0.5f, topY - dashLabelSize.y * 0.5f},
            IM_COL32(205, 239, 255, hudAlpha(235)), dashLabel);
        drawMovementKey("SHIFT", {dashCenterX - 21.0f, topY + rowStep}, 30.0f, movementKeyShift_);
        drawMovementKey("RB", {dashCenterX + 35.0f, topY + rowStep}, 17.0f, movementButtonRb_);
    }

    if (fallingFloorHintTime_ > 0.0f && width > 0.0f && height > 0.0f) {
        const float scale = (std::min)({width / 400.0f, height / 200.0f,
            std::clamp(height / 720.0f, 0.85f, 1.6f)});
        const float appear = std::clamp(fallingFloorHintTime_ / 0.14f, 0.0f, 1.0f);
        const auto color = [&](int r, int g, int b, int a) {
            return IM_COL32(r, g, b, static_cast<int>(a * appear));
        };
        const float left = x + (width - 344.0f * scale) * 0.5f;
        const float top = y + (height - 112.0f * scale) * 0.5f - 8.0f * scale * (1.0f - appear);
        const auto at = [&](float u, float v) { return ImVec2{left + u * scale, top + v * scale}; };
        draw->PushClipRect({x, y}, {x + width, y + height}, true);
        draw->AddRectFilled({x, y}, {x + width, y + height}, color(10, 7, 25, 145));
        draw->AddRectFilled(at(0, 0), at(344, 112), color(20, 15, 39, 250), 7.0f * scale);
        draw->AddRect(at(0, 0), at(344, 112), color(153, 122, 231, 230), 7.0f * scale);
        draw->AddRectFilled(at(8, 10), at(100, 72), color(45, 34, 76, 255), 4.0f * scale);
        draw->AddLine(at(109, 13), at(109, 69), color(133, 112, 190, 155), scale);

        // GIF相当の短いループをUI上で描く。ゲーム世界の床やタイマーは変更しない。
        const float phase = std::fmod(fallingFloorHintTime_, 1.18f);
        const float land = std::clamp(phase / 0.24f, 0.0f, 1.0f);
        const bool warning = phase >= 0.24f && phase < 0.61f;
        const float drop = std::clamp((phase - 0.61f) * 3.0f, 0.0f, 1.0f);
        const float shake = warning ? 2.0f * std::sin(phase * 105.0f) : 0.0f;
        const float floorY = 49.0f + 29.0f * drop * drop;
        draw->PushClipRect(at(8, 10), at(100, 72), true);
        draw->AddRectFilled(at(23 + shake, floorY), at(85 + shake, floorY + 8),
            warning ? color(240, 162, 95, 255) : color(116, 190, 232, 255), 2.0f * scale);
        if (warning) {
            draw->AddLine(at(54 + shake, floorY), at(51 + shake, floorY + 4), color(111, 54, 100, 255), scale);
            draw->AddLine(at(51 + shake, floorY + 4), at(57 + shake, floorY + 8), color(111, 54, 100, 255), scale);
        }
        const float riderY = floorY - 8.0f - 21.0f * (1.0f - land);
        draw->AddQuadFilled(at(54 + shake, riderY - 8), at(60 + shake, riderY),
            at(54 + shake, riderY + 8), at(48 + shake, riderY), color(216, 246, 255, 255));
        draw->PopClipRect();

        ImFont* font = ImGui::GetFont();
        const bool japanese = font->IsGlyphInFont(0x5D29);
        draw->AddText(font, 20.0f * scale, at(120, 17), color(214, 237, 255, 255),
            japanese ? "崩れる床" : "CRUMBLING FLOOR");
        draw->AddText(font, 15.0f * scale, at(120, 47), color(212, 201, 235, 255),
            japanese ? "乗ると少し遅れて落ちる" : "Falls after you step on it");
        draw->AddLine(at(10, 81), at(334, 81), color(133, 112, 190, 155), scale);
        draw->AddText(font, 13.0f * scale, at(120, 89), color(212, 201, 235, 255),
            japanese ? "Esc で閉じてプレイ再開" : "Esc to close and resume");

        const ImVec2 closeMin = at(306, 7);
        const ImVec2 closeMax = at(337, 38);
        const bool hovered = ImGui::IsMouseHoveringRect(closeMin, closeMax, false);
        draw->AddRectFilled(closeMin, closeMax,
            hovered ? color(109, 79, 164, 255) : color(57, 43, 94, 255), 5.0f * scale);
        draw->AddLine(at(316, 17), at(327, 28), color(235, 245, 255, 255), 2.0f * scale);
        draw->AddLine(at(327, 17), at(316, 28), color(235, 245, 255, 255), 2.0f * scale);
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) CloseFallingFloorHint();
        draw->PopClipRect();
    }

    if (titleGateTransition_ > 0.0f) {
        DrawPrismWipe(*draw, x, y, width, height, titleGateTransition_);
    } else if (prismTransitionActive_) {
        DrawPrismWipe(*draw, x, y, width, height, prismTransitionTime_);
    }

    // 小型ブロックが画面奥から飛来して一枚の壁を組み上げ、完全に隠れた瞬間に
    // ステージへ切り替える。後半は壁を奥へ崩し、隙間からプレイ画面を公開する。
    if (startTransitionActive_) {
        constexpr float buildDuration = kStartTransitionBuildDuration;
        constexpr float loadingDuration = kStartTransitionLoadingDuration;
        constexpr float openStart = buildDuration + loadingDuration;
        const bool loadingStage = startTransitionTimer_ >= buildDuration &&
            startTransitionTimer_ < openStart;
        const bool openingStage = startTransitionTimer_ >= openStart;
        // タイトルが手前へ弾み始めた直後から壁の材料を出し、収納する文字と同期させる。
        constexpr float wallBuildStart = kTitleStorageStart + 0.04f;
        const float phaseProgress = openingStage
            ? (startTransitionTimer_ - openStart) / kStartTransitionOpenDuration
            : (loadingStage
                ? 1.0f
                : (startTransitionTimer_ - wallBuildStart) /
                    (buildDuration - wallBuildStart));
        const float clampedPhase = std::clamp(phaseProgress, 0.0f, 1.0f);
        const float easedPhase = clampedPhase * clampedPhase * (3.0f - 2.0f * clampedPhase);
        const float wallProgress = openingStage ? 1.0f - easedPhase : easedPhase;

        draw->PushClipRect({x, y}, {x + width, y + height}, true);
        constexpr float blockWidth = 80.0f;
        constexpr float blockHeight = 58.0f;
        constexpr float buildEdgeWidth = 0.24f;
        const int columnCount = static_cast<int>(std::ceil(width / blockWidth)) + 1;
        const int rowCount = static_cast<int>(std::ceil(height / blockHeight)) + 1;
        const float centerColumn = static_cast<float>(columnCount - 1) * 0.5f;
        const float centerRow = static_cast<float>(rowCount - 1) * 0.5f;
        const float maximumHorizontalDistance = (std::max)(centerColumn, 1.0f);
        const float maximumVerticalDistance = (std::max)(centerRow, 1.0f);

        // 左右端から中央へ向かって組み上げる。中央行にも少し遅れを加え、
        // 最後の中央ブロックが鍵のようにはまって壁が完成する順番にする。
        const auto makeVariation = [](int column, int row) {
            uint32_t value = static_cast<uint32_t>(column) * 73856093u;
            value ^= static_cast<uint32_t>(row) * 19349663u;
            value ^= value >> 13;
            value *= 1274126177u;
            value ^= value >> 16;
            return static_cast<float>(value & 0xffffu) / 65535.0f;
        };

        for (int row = 0; row < rowCount; ++row) {
            for (int column = 0; column < columnCount; ++column) {
                const float horizontalDistance = std::abs(
                    static_cast<float>(column) - centerColumn);
                const float verticalDistance = std::abs(
                    static_cast<float>(row) - centerRow);
                const float inwardOrder = 1.0f - std::clamp(
                    horizontalDistance / maximumHorizontalDistance, 0.0f, 1.0f);
                const float centerRowOrder = 1.0f - std::clamp(
                    verticalDistance / maximumVerticalDistance, 0.0f, 1.0f);
                const float variation = makeVariation(column, row);
                const float threshold = std::clamp(
                    inwardOrder * 0.68f + centerRowOrder * 0.12f + variation * 0.05f,
                    0.0f,
                    1.0f - buildEdgeWidth);
                const float blockAmount = std::clamp(
                    (wallProgress - threshold) / buildEdgeWidth,
                    0.0f,
                    1.0f);
                if (blockAmount <= 0.0f) {
                    continue;
                }

                // 前半は奥から手前へ飛来し、後半は再び奥へ吸い込まれるように縮小する。
                const float blockScale = 0.25f + blockAmount * 0.83f;
                const float cellCenterX = x + (static_cast<float>(column) + 0.5f) * blockWidth;
                const float cellCenterY = y + (static_cast<float>(row) + 0.5f) * blockHeight;
                const float halfWidth = blockWidth * 0.5f * blockScale + 1.0f;
                const float halfHeight = blockHeight * 0.5f * blockScale + 1.0f;
                const ImVec2 minimum{cellCenterX - halfWidth, cellCenterY - halfHeight};
                const ImVec2 maximum{cellCenterX + halfWidth, cellCenterY + halfHeight};
                const int alpha = static_cast<int>(blockAmount * 255.0f);
                const int colorVariant = (column + row * 2) % 3;
                const ImU32 faceColor = colorVariant == 0
                    ? IM_COL32(18, 27, 48, alpha)
                    : colorVariant == 1
                        ? IM_COL32(26, 38, 62, alpha)
                        : IM_COL32(31, 29, 57, alpha);
                draw->AddRectFilled(minimum, maximum, faceColor, 4.0f);

                // 上辺と右辺に異なる明度を付け、平面ではなく積み上がったブロックに見せる。
                draw->AddLine(
                    {minimum.x + 3.0f, minimum.y + 3.0f},
                    {maximum.x - 3.0f, minimum.y + 3.0f},
                    IM_COL32(105, 185, 215, static_cast<int>(blockAmount * 150.0f)),
                    2.0f);
                draw->AddLine(
                    {maximum.x - 3.0f, minimum.y + 3.0f},
                    {maximum.x - 3.0f, maximum.y - 3.0f},
                    IM_COL32(82, 58, 130, static_cast<int>(blockAmount * 175.0f)),
                    3.0f);
            }
        }

        if (loadingStage) {
            const float loadingProgress = std::clamp(
                (startTransitionTimer_ - buildDuration) / loadingDuration,
                0.0f, 1.0f);
            constexpr int loadingBlockCount = 8;
            constexpr float loadingBlockSize = 26.0f;
            constexpr float loadingBlockGap = 9.0f;
            const float loadingWidth = loadingBlockCount * loadingBlockSize +
                (loadingBlockCount - 1) * loadingBlockGap;
            const float loadingLeft = x + (width - loadingWidth) * 0.5f;
            const float loadingTop = y + height * 0.5f - loadingBlockSize * 0.5f;
            const int illuminatedCount = (std::min)(
                loadingBlockCount,
                static_cast<int>(loadingProgress * static_cast<float>(loadingBlockCount + 1)));
            const float completionFlash = std::clamp(
                (loadingProgress - 0.90f) / 0.10f, 0.0f, 1.0f);
            const float flashPulse = completionFlash > 0.0f
                ? std::sin(completionFlash * kPi)
                : 0.0f;

            for (int index = 0; index < loadingBlockCount; ++index) {
                const float left = loadingLeft +
                    static_cast<float>(index) * (loadingBlockSize + loadingBlockGap);
                const ImVec2 minimum{left, loadingTop};
                const ImVec2 maximum{left + loadingBlockSize, loadingTop + loadingBlockSize};
                const bool illuminated = index < illuminatedCount;
                ImU32 faceColor = IM_COL32(30, 38, 58, 255);
                ImU32 edgeColor = IM_COL32(65, 78, 104, 255);
                if (illuminated) {
                    const bool finalBlock = index == loadingBlockCount - 1;
                    faceColor = finalBlock
                        ? IM_COL32(255, 181, 48, 255)
                        : IM_COL32(38, 211, 245, 255);
                    edgeColor = finalBlock
                        ? IM_COL32(255, 235, 160, 255)
                        : IM_COL32(190, 250, 255, 255);
                }
                if (flashPulse > 0.0f) {
                    const int white = static_cast<int>(flashPulse * 185.0f);
                    faceColor = IM_COL32(
                        (std::min)(255, static_cast<int>((faceColor >> IM_COL32_R_SHIFT) & 0xff) + white),
                        (std::min)(255, static_cast<int>((faceColor >> IM_COL32_G_SHIFT) & 0xff) + white),
                        (std::min)(255, static_cast<int>((faceColor >> IM_COL32_B_SHIFT) & 0xff) + white),
                        255);
                }
                draw->AddRectFilled(minimum, maximum, faceColor, 4.0f);
                draw->AddRect(minimum, maximum, edgeColor, 4.0f, 0, 2.0f);
            }
        }

        // ステージ切替フレームだけは継ぎ目も完全に隠し、切替前後の画像混入を防ぐ。
        if (std::abs(startTransitionTimer_ - openStart) < 0.035f) {
            draw->AddRectFilled({x, y}, {x + width, y + height}, IM_COL32(8, 12, 24, 255));
        }
        draw->PopClipRect();
    }
#endif
}

// 処理概要: StageEditorが担当する「HandleEditorInput」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
void StageEditor::HandleEditorInput(float rectX, float rectY, float rectWidth, float rectHeight) {
#ifdef USE_IMGUI
    ImGuiIO& io=ImGui::GetIO();
    if(mode_!=Mode::Editor||!gameViewHovered_||io.WantTextInput)return;
    cursorPosition_.x=std::clamp(cursorPosition_.x,kTileWorldSize*0.5f,(static_cast<float>(stageWidth_)-0.5f)*kTileWorldSize);
    cursorPosition_.y=std::clamp(cursorPosition_.y,kTileWorldSize*0.5f,(static_cast<float>(stageHeight_)-0.5f)*kTileWorldSize);
    cursorPosition_.z=0.0f;

    int mouseGridX = -1;
    int mouseGridY = -1;
    // カメラ移動でマウス直下のマスが変わっても、選択中のマスを維持する。
    const bool cameraPanning = !io.KeyCtrl && !io.KeyAlt &&
        (ImGui::IsKeyDown(ImGuiKey_W) != ImGui::IsKeyDown(ImGuiKey_S) ||
         ImGui::IsKeyDown(ImGuiKey_A) != ImGui::IsKeyDown(ImGuiKey_D));
    const bool mouseOnGrid = !cameraPanning && MouseToGrid(
        io.MousePos.x, io.MousePos.y,
        rectX, rectY, rectWidth, rectHeight,
        mouseGridX, mouseGridY
    );
    if (mouseOnGrid) {
        cursorPosition_ = GridToWorld(mouseGridX, mouseGridY);
        const bool leftPainting = !io.KeyAlt && ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const bool rightPainting = ImGui::IsMouseDown(ImGuiMouseButton_Right);
        if ((leftPainting || rightPainting) &&
            (mouseGridX != lastPaintGridX_ || mouseGridY != lastPaintGridY_)) {
            if (rightPainting) {
                EraseTile(mouseGridX, mouseGridY);
            } else {
                if (IsTileItem(selectedItemId_)) PaintTile(mouseGridX, mouseGridY);
                else PlaceItem();
            }
            lastPaintGridX_ = mouseGridX;
            lastPaintGridY_ = mouseGridY;
        }
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        lastPaintGridX_ = lastPaintGridY_ = -1;
    }
    if(ImGui::IsKeyPressed(ImGuiKey_Enter))PlaceItem();
    if(ImGui::IsKeyPressed(ImGuiKey_Space)||ImGui::IsKeyPressed(ImGuiKey_Delete)||ImGui::IsKeyPressed(ImGuiKey_Backspace))RemoveNearest();
    if(ImGui::IsKeyPressed(ImGuiKey_R))RotateCursor();
    if(io.KeyCtrl&&ImGui::IsKeyPressed(ImGuiKey_Z))Undo();
    if(io.KeyCtrl&&ImGui::IsKeyPressed(ImGuiKey_Y))Redo();
#endif
}

bool StageEditor::MouseToGrid(
    float mouseX,
    float mouseY,
    float rectX,
    float rectY,
    float rectWidth,
    float rectHeight,
    int& gridX,
    int& gridY
) const {
#ifdef USE_IMGUI
    if (!object3dCommon_ || !object3dCommon_->GetDefaultCamera() ||
        rectWidth <= 0.0f || rectHeight <= 0.0f) {
        return false;
    }
    const float ndcX = ((mouseX - rectX) / rectWidth) * 2.0f - 1.0f;
    const float ndcY = 1.0f - ((mouseY - rectY) / rectHeight) * 2.0f;
    const Matrix4x4 inverseViewProjection = Math::Inverse(
        object3dCommon_->GetDefaultCamera()->GetViewProjectionMatrix()
    );
    Vector4 nearPoint = TransformPoint4({ndcX, ndcY, 0.0f, 1.0f}, inverseViewProjection);
    Vector4 farPoint = TransformPoint4({ndcX, ndcY, 1.0f, 1.0f}, inverseViewProjection);
    if (std::abs(nearPoint.w) < 0.00001f || std::abs(farPoint.w) < 0.00001f) {
        return false;
    }
    nearPoint.x /= nearPoint.w; nearPoint.y /= nearPoint.w; nearPoint.z /= nearPoint.w;
    farPoint.x /= farPoint.w; farPoint.y /= farPoint.w; farPoint.z /= farPoint.w;
    const float directionZ = farPoint.z - nearPoint.z;
    if (std::abs(directionZ) < 0.00001f) {
        return false;
    }
    const float t = -nearPoint.z / directionZ;
    if (t < 0.0f) {
        return false;
    }
    const float worldX = nearPoint.x + (farPoint.x - nearPoint.x) * t;
    const float worldY = nearPoint.y + (farPoint.y - nearPoint.y) * t;
    gridX = static_cast<int>(std::floor(worldX / kTileWorldSize));
    gridY = static_cast<int>(std::floor(worldY / kTileWorldSize));
    return TileIndex(gridX, gridY) >= 0;
#else
    (void)mouseX; (void)mouseY; (void)rectX; (void)rectY;
    (void)rectWidth; (void)rectHeight; (void)gridX; (void)gridY;
    return false;
#endif
}

// 処理概要: 更新済みの状態を使用して、担当する表示またはデバッグUIを描画する。
// 注意事項: GPUリソースと描画パイプラインが初期化済みであることを前提とする。
void StageEditor::DrawGridOverlay(float rectX, float rectY, float rectWidth, float rectHeight) {
#ifdef USE_IMGUI
    if (!object3dCommon_ || !object3dCommon_->GetDefaultCamera()) return;
    const Matrix4x4& viewProjection = object3dCommon_->GetDefaultCamera()->GetViewProjectionMatrix();
    auto project = [&](const Vector3& point, ImVec2& screen) {
        const Vector4 clip = TransformPoint4({point.x, point.y, point.z, 1.0f}, viewProjection);
        if (clip.w <= 0.001f) return false;
        const float ndcX = clip.x / clip.w;
        const float ndcY = clip.y / clip.w;
        screen = {
            rectX + (ndcX * 0.5f + 0.5f) * rectWidth,
            rectY + (-ndcY * 0.5f + 0.5f) * rectHeight
        };
        return true;
    };
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect({rectX, rectY}, {rectX + rectWidth, rectY + rectHeight}, true);
    if (showGrid_) {
        const ImU32 gridColor = IM_COL32(90, 175, 255, 70);
        for (int x = 0; x <= stageWidth_; ++x) {
            ImVec2 a{}, b{};
            if (project({x * kTileWorldSize, 0.0f, 0.01f}, a) &&
                project({x * kTileWorldSize, stageHeight_ * kTileWorldSize, 0.01f}, b)) {
                draw->AddLine(a, b, gridColor, 1.0f);
            }
        }
        for (int y = 0; y <= stageHeight_; ++y) {
            ImVec2 a{}, b{};
            if (project({0.0f, y * kTileWorldSize, 0.01f}, a) &&
                project({stageWidth_ * kTileWorldSize, y * kTileWorldSize, 0.01f}, b)) {
                draw->AddLine(a, b, gridColor, 1.0f);
            }
        }
    }
    // 実際の1マスは拡大せず、選択位置の目印だけを画面座標で表示する。
    // セルが数ピクセルに縮む距離でも、濃い縁付きのカーソルを見失わない。
    ImVec2 center{};
    if (project(cursorPosition_, center) &&
        center.x >= rectX && center.x <= rectX + rectWidth &&
        center.y >= rectY && center.y <= rectY + rectHeight) {
        constexpr float half = 9.0f;
        constexpr float corner = 5.0f;
        const auto brackets = [&](ImU32 color, float thickness) {
            for (int sx : {-1, 1}) {
                for (int sy : {-1, 1}) {
                    const ImVec2 p{center.x + sx * half, center.y + sy * half};
                    draw->AddLine(p, {p.x - sx * corner, p.y}, color, thickness);
                    draw->AddLine(p, {p.x, p.y - sy * corner}, color, thickness);
                }
            }
        };
        brackets(IM_COL32(14, 19, 41, 245), 4.0f);
        brackets(IM_COL32(151, 237, 255, 255), 2.0f);
    }
    draw->PopClipRect();
#else
    (void)rectX; (void)rectY; (void)rectWidth; (void)rectHeight;
#endif
}

// 処理概要: StageEditorが担当する「PaintTile」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
void StageEditor::PaintTile(int gridX, int gridY) {
    const int index = TileIndex(gridX, gridY);
    if (index < 0 || !IsTileItem(selectedItemId_) || tiles_[index] == selectedItemId_) return;
    PushUndo();
    tiles_[index] = selectedItemId_;
    if (tileObjects_.size() != tiles_.size()) {
        RebuildObjects();
    } else {
        Placement tile;
        tile.itemId = selectedItemId_;
        tile.position = GridToWorld(gridX, gridY);
        tile.scale = {1.0f, 1.0f, 1.0f};
        tileObjects_[index] = CreateObject(tile);
    }
    status_ = "マスに配置しました";
}

// 処理概要: StageEditorが担当する「EraseTile」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
void StageEditor::EraseTile(int gridX, int gridY) {
    const int index = TileIndex(gridX, gridY);
    if (index >= 0 && tiles_[index] != 0) {
        PushUndo();
        tiles_[index] = 0;
        if (index < static_cast<int>(tileObjects_.size())) tileObjects_[index].reset();
        status_ = "マスを空にしました";
        return;
    }
    cursorPosition_ = GridToWorld(gridX, gridY);
    RemoveNearest();
}

// 処理概要: 外部から渡された値を、担当オブジェクトの状態へ反映する。
// 注意事項: 必要に応じて範囲制限や依存データの再計算も行う。
void StageEditor::SetMode(Mode mode){
    if(mode_==mode)return;
    prismTransitionActive_ = false;
    prismTransitionOnCovered_ = {};
    mode_=mode;
    if (mode_ == Mode::GamePlay) { ResetPlayer(); gameFlowState_=GameFlowState::Title; RefreshSaveDataAvailability(); }
    status_=mode==Mode::Editor?"編集モードに切り替えました":"試遊モードに切り替えました";
}

// 処理概要: フレーム入力と経過時間を反映し、担当する状態を更新する。
// 注意事項: 描画前に呼び出し、前フレームの状態との順序を保つ。
void StageEditor::OpenGimmickGuide(bool fromPlaying) {
    gimmickGuideFromPlaying_ = fromPlaying;
    gimmickGuideCategoryFocused_ = true;
    selectedGimmickGuideCategory_ = 0;
    selectedGimmickGuideEntry_ = 0;
    gimmickGuidePulseTimer_ = 0.0f;
    gameFlowState_ = GameFlowState::GimmickGuide;
}

void StageEditor::BeginPrismTransition(std::function<void()> onCovered) {
    if (prismTransitionActive_) return;
    prismTransitionOnCovered_ = std::move(onCovered);
    prismTransitionTime_ = 0.0f;
    prismTransitionActive_ = true;
}

void StageEditor::UpdatePrismTransition(float deltaTime) {
    prismTransitionTime_ += deltaTime;
    if (prismTransitionTime_ >= kPrismSwitchTime && prismTransitionOnCovered_) {
        // リセットや読込を伴う切替も、全面が覆われた時点で一度だけ実行する。
        auto onCovered = std::move(prismTransitionOnCovered_);
        prismTransitionOnCovered_ = {};
        onCovered();
    }
    if (prismTransitionTime_ >= kPrismEndTime) {
        prismTransitionActive_ = false;
    }
}

void StageEditor::UpdateFallingFloorHint(float deltaTime) {
    const bool canShow = mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Playing &&
        !prismTransitionActive_ && !goalReached_ && !respawnEffectActive_ &&
        playerGrounded_ && supportingFallingFloor_ == static_cast<size_t>(-1);
    if (!canShow || fallingFloorHintSeen_) return;

    // 右/左どちらから近づいても、進行方向の手前にある床だけを案内する。
    const bool nearby = [&] {
        for (size_t i = 0; i < placements_.size(); ++i) {
            if (placements_[i].itemId != 28 || i >= runtimeFallingFloors_.size() ||
                !runtimeFallingFloors_[i] ||
                runtimeFallingFloors_[i]->GetPhase() != FallingFloorPhase::Waiting) continue;
            const Vector3 floor = GetRuntimePlacementPosition(i);
            const float forward = (floor.x - playerPosition_.x) * playerFacingDirection_;
            const float gap = forward - GetPlacementHalfExtents(placements_[i]).x;
            if (gap > 0.75f && gap <= 7.0f &&
                std::abs(floor.y - (playerPosition_.y - kPlayerHalfSize)) <= 2.0f) return true;
        }
        return false;
    }();
    if (nearby) {
        // リトライや別ステージへの移動後も、この起動中は繰り返さない。
        fallingFloorHintSeen_ = true;
        fallingFloorHintTime_ = deltaTime;
        movementKeyA_ = movementKeyD_ = movementKeySpace_ = false;
        movementKeyShift_ = movementButtonRb_ = false;
    }
}

void StageEditor::CloseFallingFloorHint() {
    fallingFloorHintTime_ = 0.0f;
    suppressStartJumpUntilReleased_ = true;
}

void StageEditor::UpdateGameFlow(Input* input) {
    if (!input) return;
    if (gameFlowState_ == GameFlowState::Playing && goalReached_) return;
    constexpr float deltaTime = 1.0f / 60.0f;
    constexpr float startTransitionDuration = kStartTransitionDuration;
    // 壁が完成してロードブロックが全点灯した瞬間にステージへ切り替える。
    constexpr float startTransitionSwitchTime =
        kStartTransitionBuildDuration + kStartTransitionLoadingDuration;
    startGoTimer_=(std::max)(0.0f,startGoTimer_-deltaTime);

    const bool escapePressed = input->TriggerKey(DIK_ESCAPE);

    if (gameFlowState_ == GameFlowState::GimmickGuide) {
        const std::vector<int> visibleCategories = GetVisibleGimmickGuideCategories();
        auto categoryIt = std::find(visibleCategories.begin(), visibleCategories.end(),
            selectedGimmickGuideCategory_);
        int categorySlot = categoryIt == visibleCategories.end() ? 0 :
            static_cast<int>(std::distance(visibleCategories.begin(), categoryIt));
        selectedGimmickGuideCategory_ = visibleCategories[categorySlot];
        const bool focusCategory = input->TriggerKey(DIK_UP) ||
            input->TriggerGamepadButton(XINPUT_GAMEPAD_DPAD_UP);
        const bool focusEntry = input->TriggerKey(DIK_DOWN) ||
            input->TriggerGamepadButton(XINPUT_GAMEPAD_DPAD_DOWN);
        if (focusCategory != focusEntry) gimmickGuideCategoryFocused_ = focusCategory;
        const bool left = input->TriggerKey(DIK_LEFT) ||
            input->TriggerGamepadButton(XINPUT_GAMEPAD_DPAD_LEFT);
        const bool right = input->TriggerKey(DIK_RIGHT) ||
            input->TriggerGamepadButton(XINPUT_GAMEPAD_DPAD_RIGHT);
        const int move = static_cast<int>(right) - static_cast<int>(left);
        const int categoryShortcut = static_cast<int>(input->TriggerKey(DIK_E)) -
            static_cast<int>(input->TriggerKey(DIK_Q));
        const int entryShortcut = static_cast<int>(input->TriggerKey(DIK_D)) -
            static_cast<int>(input->TriggerKey(DIK_A));
        if (categoryShortcut != 0) gimmickGuideCategoryFocused_ = true;
        else if (entryShortcut != 0) gimmickGuideCategoryFocused_ = false;
        const int categoryMove = categoryShortcut != 0 ? categoryShortcut : move;
        const int entryMove = entryShortcut != 0 ? entryShortcut : move;
        const int categoryCount = static_cast<int>(visibleCategories.size());
        if (gimmickGuideCategoryFocused_ && categoryMove != 0 && categoryCount > 1) {
            categorySlot = (categorySlot + categoryMove + categoryCount) % categoryCount;
            selectedGimmickGuideCategory_ = visibleCategories[categorySlot];
            selectedGimmickGuideEntry_ =
                GetGimmickGuideEntriesForCategory(selectedGimmickGuideCategory_).front();
            gimmickGuidePulseTimer_ = 0.0f;
        }

        const std::vector<int> categoryEntries =
            GetGimmickGuideEntriesForCategory(selectedGimmickGuideCategory_);
        const int categoryItemCount = static_cast<int>(categoryEntries.size());
        auto entryIt = std::find(categoryEntries.begin(), categoryEntries.end(),
            selectedGimmickGuideEntry_);
        int localEntry = entryIt == categoryEntries.end() ? 0 :
            static_cast<int>(std::distance(categoryEntries.begin(), entryIt));
        if (!gimmickGuideCategoryFocused_ && entryMove != 0 && categoryItemCount > 1) {
            localEntry = (localEntry + entryMove + categoryItemCount) % categoryItemCount;
            selectedGimmickGuideEntry_ = categoryEntries[localEntry];
            gimmickGuidePulseTimer_ = 0.0f;
        }

        const bool tabPressed = input->TriggerKey(DIK_TAB);
        const bool acceptGuide = input->TriggerKey(DIK_RETURN) ||
            input->TriggerKey(DIK_SPACE) ||
            input->TriggerGamepadButton(XINPUT_GAMEPAD_A);
        if (gimmickGuideFromPlaying_ && (tabPressed || escapePressed)) {
            BeginPrismTransition([this] {
                gameFlowState_ = GameFlowState::Playing;
                gimmickGuideFromPlaying_ = false;
                suppressStartJumpUntilReleased_ = true;
                status_ = "ギミックガイドを閉じました";
            });
        } else if (!gimmickGuideFromPlaying_ && escapePressed) {
            BeginPrismTransition([this] {
                gameFlowState_ = GameFlowState::StageSelect;
                status_ = "ステージ選択に戻りました";
            });
        } else if (!gimmickGuideFromPlaying_ && acceptGuide) {
            BeginPrismTransition([this] {
                gameFlowState_ = GameFlowState::IntroCamera;
                introCameraTimer_ = 0.0f;
                suppressStartJumpUntilReleased_ = true;
                status_ = "ギミックガイドの確認を完了しました";
            });
        }
        return;
    }

    if (gameFlowState_ == GameFlowState::Playing && input->TriggerKey(DIK_TAB)) {
        BeginPrismTransition([this] {
            OpenGimmickGuide(true);
            status_ = "ギミックガイドを開きました";
        });
        return;
    }
#ifdef PLAYER_RELEASE
    if (escapePressed && gameFlowState_ == GameFlowState::Pause) {
        BeginPrismTransition([this] {
            gameFlowState_ = pauseReturnState_;
            suppressStartJumpUntilReleased_ = true;
            status_ = "一時停止を解除しました";
        });
        return;
    }
    if (escapePressed &&
        (gameFlowState_ == GameFlowState::IntroCamera ||
         gameFlowState_ == GameFlowState::Countdown ||
         gameFlowState_ == GameFlowState::Playing)) {
        pauseReturnState_ = gameFlowState_;
        selectedPauseOption_ = 0;
        pauseMenuPulseTimer_ = 0.0f;
        BeginPrismTransition([this] {
            gameFlowState_ = GameFlowState::Pause;
            status_ = "一時停止しました";
        });
        return;
    }
#endif
    // セレクトや遷移中からのEscは従来どおりタイトルへ戻す。
    if ((gameFlowState_ != GameFlowState::Title || startTransitionActive_) && escapePressed) {
        if (titleGateTransition_ > 0.0f) return;
        BeginPrismTransition([this] {
            ResetRuntimeState();
            gameFlowState_ = GameFlowState::Title;
            titleLetterAnimationTimer_ = 0.0f;
            titlePromptBlinkTimer_ = 0.0f;
            titleAmbientBlockTimer_ = 0.0f;
            titleStartParticles_.clear();
            RefreshSaveDataAvailability();
            status_ = "タイトルに戻りました";
        });
        return;
    }

#ifdef PLAYER_RELEASE
    if (gameFlowState_ == GameFlowState::Pause) {
        const bool selectUp = input->TriggerKey(DIK_W) ||
            input->TriggerKey(DIK_UP) ||
            input->TriggerGamepadButton(XINPUT_GAMEPAD_DPAD_UP);
        const bool selectDown = input->TriggerKey(DIK_S) ||
            input->TriggerKey(DIK_DOWN) ||
            input->TriggerGamepadButton(XINPUT_GAMEPAD_DPAD_DOWN);
        if (selectUp) selectedPauseOption_ = 0;
        if (selectDown) selectedPauseOption_ = 1;

        const bool pauseAccept = input->TriggerKey(DIK_RETURN) ||
            input->TriggerKey(DIK_SPACE) ||
            input->TriggerGamepadButton(XINPUT_GAMEPAD_A);
        if (pauseAccept && selectedPauseOption_ == 0) {
            BeginPrismTransition([this] {
                const auto& stage = GetReleaseStage(selectedReleaseStage_);
                if (LoadStage(stage.path)) {
                    gameFlowState_ = GameFlowState::Countdown;
                    startCountdownTimer_ = 0.0f;
                    countdownImpactBeat_ = -1;
                    countdownImpactEmitted_ = false;
                    suppressStartJumpUntilReleased_ = true;
                    status_ = std::string("再開しました：") + stage.label;
                } else {
                    gameFlowState_ = GameFlowState::Pause;
                    ShowRuntimeMessage("STAGE LOAD FAILED", 1.5f);
                }
            });
        } else if (pauseAccept && selectedPauseOption_ == 1) {
            BeginPrismTransition([this] {
                ResetRuntimeState();
                gameFlowState_ = GameFlowState::StageSelect;
                stageSelectPulseTimer_ = 0.0f;
                status_ = "ステージ選択に戻りました";
            });
        }
        return;
    }
#endif

    // フェードの中央（画面が完全に黒い瞬間）でタイトルからゲームへ切り替える。
    // 演出中は追加の決定入力を受け付けず、二重開始を防止する。
    if (startTransitionActive_) {
        const float previousTimer = startTransitionTimer_;
        startTransitionTimer_ += deltaTime;

        if (previousTimer < startTransitionSwitchTime &&
            startTransitionTimer_ >= startTransitionSwitchTime) {
            gameFlowState_ = GameFlowState::Controls;
        }

        if (startTransitionTimer_ >= startTransitionDuration) {
            startTransitionActive_ = false;
            startTransitionContinue_ = false;
            startTransitionTimer_ = 0.0f;
        }
        return;
    }

#ifdef PLAYER_RELEASE
    if (titleGateTransition_ > 0.0f) {
        const float previous = titleGateTransition_;
        titleGateTransition_ += deltaTime;
        if (previous < kTitleGateBurstTime && titleGateTransition_ >= kTitleGateBurstTime) {
            EmitTitleStartParticles(true);
        }
        if (previous < kPrismSwitchTime && titleGateTransition_ >= kPrismSwitchTime) {
            gameFlowState_ = GameFlowState::Controls;
            titleStartParticles_.clear();
            status_ = "操作説明を開きました";
        }
        if (titleGateTransition_ >= kPrismEndTime) titleGateTransition_ = 0.0f;
        return;
    }
    if (gameFlowState_ == GameFlowState::StageSelect) {
        if (stageTwoUnlockTime_ > 0.0f) {
            stageTwoUnlockTime_ = (std::max)(0.0f, stageTwoUnlockTime_ - deltaTime);
            if (stageTwoUnlockTime_ == 0.0f) selectedReleaseStage_ = 1;
            return;
        }
        if (!stageTwoUnlocked_) selectedReleaseStage_ = 0;
        const bool selectLeft = input->TriggerKey(DIK_A) ||
            input->TriggerKey(DIK_LEFT) ||
            input->TriggerGamepadButton(XINPUT_GAMEPAD_DPAD_LEFT);
        const bool selectRight = input->TriggerKey(DIK_D) ||
            input->TriggerKey(DIK_RIGHT) ||
            input->TriggerGamepadButton(XINPUT_GAMEPAD_DPAD_RIGHT);
        if (selectLeft) selectedReleaseStage_ = 0;
        if (selectRight && stageTwoUnlocked_) selectedReleaseStage_ = 1;

        const bool selectAccept = input->TriggerKey(DIK_RETURN) ||
            input->TriggerKey(DIK_SPACE) ||
            input->TriggerGamepadButton(XINPUT_GAMEPAD_A);
        if (selectAccept) {
            BeginPrismTransition([this] {
                const auto& stage = GetReleaseStage(selectedReleaseStage_);
                if (LoadStage(stage.path)) {
                    // ロード後に登場ギミックを確認し、決定後に従来の遷移へ進む。
                    OpenGimmickGuide(false);
                    suppressStartJumpUntilReleased_ = true;
                    status_ = std::string("製品版ステージを選びました：") +
                        stage.label;
                } else {
                    ShowRuntimeMessage("STAGE LOAD FAILED", 1.5f);
                }
            });
        }
        return;
    }
#endif

    if (gameFlowState_ == GameFlowState::IntroCamera) {
        // ステージ紹介中はカメラだけを移動させる。
        // 自機はスタート地点へ固定し、カメラ演出や直前の入力状態によって
        // ワールド座標が変化しないよう毎フレーム明示的に戻す。
        playerPosition_ = playerRespawnPosition_;
        playerPosition_.z = 0.0f;
        playerVelocity_ = {};
        playerGrounded_ = false;
        if (playerObject_) {
            ApplyPlayerVisualTransform();
        }

        const bool skipIntro=introCameraSeen_ && (
            input->TriggerKey(DIK_RETURN) || input->TriggerKey(DIK_SPACE) ||
            input->TriggerGamepadButton(XINPUT_GAMEPAD_A));
        if(skipIntro){
            // 初回閲覧後は全景紹介だけを省略し、開始タイミングを示す短いカウントへ移る。
            gameFlowState_=GameFlowState::Countdown;
            startCountdownTimer_=0.0f;
            return;
        }

        // 演出中はUpdatePlayer/UpdateRuntimeObjectsが呼ばれないため、
        // 自機・敵・ギミックを停止したままカメラだけを進められる。
        introCameraTimer_ = (std::min)(kIntroCameraDuration,introCameraTimer_+deltaTime);
        if (introCameraTimer_ >= kIntroCameraDuration) {
            // スタート地点へ完全に戻った後、独立した3カウントへ進む。
            introCameraSeen_=true;
            gameFlowState_=GameFlowState::Countdown;
            startCountdownTimer_=0.0f;
        }
        return;
    }

    if (gameFlowState_ == GameFlowState::Countdown) {
        startCountdownTimer_=(std::min)(kStartCountdownDuration,startCountdownTimer_+deltaTime);
        if (startCountdownTimer_>=kStartCountdownDuration) {
            gameFlowState_=GameFlowState::Playing;
            startGoTimer_=kStartGoDuration;
        }
        return;
    }

    if (gameFlowState_ == GameFlowState::GameOver) {
        gameOverTimer_ += deltaTime;
        if (gameOverExitActive_) {
            gameOverExitTimer_ += deltaTime;
            if (gameOverExitTimer_ >= kGameOverExitDuration) {
                // 壁が外側へ崩れ切ってからランタイムを戻し、場面転換を明確にする。
                BeginPrismTransition([this] {
                    ResetRuntimeState();
                    gameFlowState_ = GameFlowState::Countdown;
                    startCountdownTimer_ = 0.0f;
                    countdownImpactBeat_ = -1;
                    countdownImpactEmitted_ = false;
                    suppressStartJumpUntilReleased_ = true;
                    gameOverExitActive_ = false;
                    gameOverExitTimer_ = 0.0f;
                });
            }
            return;
        }
        const bool retry = input->TriggerKey(DIK_RETURN) ||
            input->TriggerKey(DIK_SPACE) ||
            input->TriggerGamepadButton(XINPUT_GAMEPAD_A);
        if (gameOverTimer_ >= kGameOverInputDelay && retry) {
            gameOverExitActive_ = true;
            gameOverExitTimer_ = 0.0f;
        }
        return;
    }

    const bool accept = input->TriggerKey(DIK_RETURN) || input->TriggerKey(DIK_SPACE) ||
        input->TriggerGamepadButton(XINPUT_GAMEPAD_A);
    const bool continueGame = input->TriggerKey(DIK_C) ||
        input->TriggerGamepadButton(XINPUT_GAMEPAD_Y);
    if (gameFlowState_ == GameFlowState::Controls) {
        if (accept) {
            BeginPrismTransition([this] {
#ifdef PLAYER_RELEASE
                gameFlowState_ = GameFlowState::StageSelect;
                stageSelectPulseTimer_ = 0.0f;
#else
                gameFlowState_ = GameFlowState::IntroCamera;
                introCameraTimer_ = 0.0f;
                suppressStartJumpUntilReleased_ = true;
#endif
            });
        }
    } else if (gameFlowState_ == GameFlowState::Title) {
#ifdef PLAYER_RELEASE
        if (accept) {
            selectedReleaseStage_ = 0;
            titleStartParticles_.clear();
            titleGateTransition_ = 0.001f;
        }
#else
        if (continueGame && hasSaveData_) {
            ResetRuntimeState();
            // ステージ読込はフェード開始前に完了させる。
            // LoadStage()内のリセットで演出状態が解除されることを防ぎ、
            // 読込後の画面も黒い切り替え境界で自然に隠す。
            if (LoadSavedProgress()) {
                startTransitionActive_ = true;
                startTransitionContinue_ = true;
                suppressStartJumpUntilReleased_ = true;
            }
        } else if (accept) {
            ResetRuntimeState();
            EmitTitleStartParticles();
            // 決定パーティクルと同時に、タイトルを中央から左右へ開く遷移を開始する。
            startTransitionActive_ = true;
            startTransitionContinue_ = false;
            suppressStartJumpUntilReleased_ = true;
        }
#endif
    } else if (gameFlowState_ == GameFlowState::Clear) {
        const Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
        clearPresentation_.Update(deltaTime, camera, input->TriggerKey(DIK_RETURN));
        if (clearPresentation_.IsExitComplete()) {
            BeginPrismTransition([this] {
                ResetRuntimeState();
                gameFlowState_ = GameFlowState::StageSelect;
                status_ = "クリア後、ステージ選択に戻りました";
            });
        }
    }
}
// 処理概要: 担当する状態を再利用可能な初期値へ戻す。
// 注意事項: リセット後も参照先とコンテナの整合性を保つ。
void StageEditor::ResetPlayer() {
    ResetRuntimeState();
}

// 処理概要: 担当する状態を再利用可能な初期値へ戻す。
// 注意事項: リセット後も参照先とコンテナの整合性を保つ。
void StageEditor::ResetRuntimeState() {
    fallingFloorHintTime_ = 0.0f;
    titleStartParticles_.clear();
    runtimeTime_ = 0.0f;
    clearPlayFrames_ = 0;
    runtimeMessageTimer_ = 0.0f;
    doorCooldown_ = 0.0f;
    clearPresentation_.Reset();
    gameOverTimer_ = 0.0f;
    gameOverExitActive_ = false;
    gameOverExitTimer_ = 0.0f;
    startTransitionTimer_ = 0.0f;
    titleGateTransition_ = 0.0f;
    startTransitionActive_ = false;
    startTransitionContinue_ = false;
    introCameraTimer_ = 0.0f;
    startCountdownTimer_ = 0.0f;
    countdownImpactBeat_ = -1;
    countdownImpactEmitted_ = false;
    startGoTimer_ = 0.0f;
    suppressStartJumpUntilReleased_ = false;
    playerLives_ = kMaxPlayerLives;
    lifeChangeAmount_ = 0;
    lifeChangedSlot_ = -1;
    lifeChangeTimer_ = 0.0f;
    movementHudPlayingTime_ = 0.0f;
    movementKeyA_ = false;
    movementKeyD_ = false;
    movementKeySpace_ = false;
    movementKeyShift_ = movementButtonRb_ = false;
    gimmickGuideFromPlaying_ = false;
    selectedGimmickGuideCategory_ = 0;
    selectedGimmickGuideEntry_ = 0;
    gimmickGuidePulseTimer_ = 0.0f;
    respawnEffectActive_ = false;
    respawnEffectFromFall_ = false;
    respawnEffectTimer_ = 0.0f;
    respawnEffectOrigin_ = {};
    playerFlashTimer_ = 0.0f;
    playerDamageCooldown_ = 0.0f;
    playerFacingDirection_ = 1;
    playerFacingTarget_ = 1;
    playerFacingAngle_ = 0.0f;
    playerTurnStartAngle_ = 0.0f;
    playerTurnTargetAngle_ = 0.0f;
    playerTurnTimer_ = kPlayerTurnDuration;
    playerTurnLean_ = 0.0f;
    runtimeMessage_.clear();
    collectedStars_ = 0;
    collectedBubbles_ = 0;
    keyCount_ = 0;
    pSwitchActive_ = false;
    onOffActive_ = true;
    goalReached_ = false;
    goalFireworkTime_ = 0.0f;
    goalFireworkCue_ = 0;
    goalFireworkPlacement_ = static_cast<size_t>(-1);
    for (size_t i = 0; i < placements_.size() && i < objects_.size(); ++i) {
        if (placements_[i].itemId == 17 && objects_[i]) {
            objects_[i]->SetModel(ModelManager::Load("Resources/Goal/PrismBeacon", "prism_beacon.obj"));
        }
    }
    runtimeTileActive_.assign(tiles_.size(), 1);
    runtimePlacementActive_.assign(placements_.size(), 1);
    runtimePlacementTouching_.assign(placements_.size(), 0);
    runtimePlacementPositions_.resize(placements_.size());
    runtimeEnemyBehaviors_.clear();
    runtimeEnemyBehaviors_.resize(placements_.size());
    runtimeFallingFloors_.clear();
    runtimeFallingFloors_.resize(placements_.size());
    runtimeJumpPadTimers_.assign(placements_.size(), 0.0f);
    runtimeSavePointUsed_.assign(placements_.size(), 0);

    playerRespawnPosition_ = GridToWorld(1, 2);
    for (size_t i = 0; i < placements_.size(); ++i) {
        runtimePlacementPositions_[i] = placements_[i].position;
        const float initialDirection = (i % 2 == 0) ? 1.0f : -1.0f;
        runtimeEnemyBehaviors_[i] = CreateEnemyBehavior(
            placements_[i].itemId, initialDirection);
        if (placements_[i].itemId == 28) {
            runtimeFallingFloors_[i] = std::make_unique<FallingFloorBehavior>();
        }
        if (placements_[i].itemId == 25) playerRespawnPosition_ = placements_[i].position;
        if (placements_[i].itemId == 5) runtimePlacementActive_[i] = 0;
        // 新規ゲームでは使用済み表示も初期色へ戻す。
        if (placements_[i].itemId == 31 &&
            i < objects_.size() && objects_[i]) {
            if (const ItemDefinition* definition=FindItem(placements_[i].itemId)) {
                objects_[i]->SetColor(definition->color);
            }
            objects_[i]->SetModel(ModelManager::Load(
                "Resources/System/PrismSaveFlag", "prism_save_flag_inactive.obj"));
        }
    }
    playerRespawnPosition_.z = 0.0f;
    RespawnPlayer(false);
}

// 処理概要: StageEditorが担当する「RespawnPlayer」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
void StageEditor::RespawnPlayer(bool damaged) {
    if (playerObject_ && playerObject_->GetModel() != playerIdleModel_) {
        playerObject_->SetModel(playerIdleModel_);
    }
    playerStepPhase_ = 0.0f;
    playerLandingTime_ = 0.0f;
    playerJumpBoostTime_ = 0.0f;
    playerVerticalJump_ = false;
    playerMotionBob_ = 0.0f;
    playerMotionLean_ = 0.0f;
    playerMotionStretch_ = 0.0f;
    supportingFallingFloor_ = static_cast<size_t>(-1);
    airDashUsed_ = false;
    airDashFrames_ = 0;
    airDashReadyFlash_ = 0.0f;
    playerPosition_ = playerRespawnPosition_;
    playerPosition_.z = 0.0f;
    playerVelocity_ = {};
    playerGrounded_ = false;
    playerFlashTimer_ = damaged ? 0.8f : 0.0f;
    playerDamageCooldown_ = damaged ? 1.0f : 0.0f;
    if (damaged) ShowRuntimeMessage("DAMAGE!  RESPAWN", 1.2f);
    if (playerObject_) {
        ApplyPlayerVisualTransform();
    }
}

void StageEditor::RestoreDefeatedEnemies() {
    for (size_t i = 0; i < placements_.size(); ++i) {
        if (placements_[i].itemId < 22 || placements_[i].itemId > 24 ||
            IsRuntimePlacementActive(i)) continue;

        runtimePlacementPositions_[i] = placements_[i].position;
        auto& behavior = runtimeEnemyBehaviors_[i];
        behavior = CreateEnemyBehavior(placements_[i].itemId, (i % 2 == 0) ? 1.0f : -1.0f);
        runtimePlacementActive_[i] = 1;
        runtimePlacementTouching_[i] = 0;
        if (i < objects_.size() && objects_[i]) {
            ApplyPlacementVisualTransform(objects_[i].get(), placements_[i], placements_[i].position);
            if (behavior->UsesFacingRotation()) {
                Vector3 rotation = GetPlacementModelRotation(placements_[i]);
                rotation.y += behavior->GetFacingAngle();
                objects_[i]->SetRotation(rotation);
            }
            if (const auto* definition = FindItem(placements_[i].itemId)) {
                objects_[i]->SetColor(definition->color);
            }
        }
    }
}

// 処理概要: ミスした位置でプレイヤーを小型ブロックへ分解する演出を開始する。
// 注意事項: 演出中は通常のプレイヤー更新と敵・ギミック更新を止め、重複発動を防ぐ。
void StageEditor::BeginRespawnEffect(bool fellOutOfStage) {
    if (respawnEffectActive_) return;
    ChangePlayerLives(-1);
    respawnEffectActive_ = true;
    respawnEffectFromFall_ = fellOutOfStage;
    respawnEffectTimer_ = 0.0f;
    respawnEffectOrigin_ = playerPosition_;
    playerVelocity_ = {};
    playerGrounded_ = false;
    playerDamageCooldown_ = kRespawnEffectDuration + 0.5f;

    for (auto& block : respawnEffectBlocks_) {
        if (!block.object) continue;
        block.object->SetPosition(respawnEffectOrigin_);
        block.object->SetRotation({});
        block.object->SetScale({0.14f, 0.14f, 0.14f});
        block.object->SetColor(block.color);
        block.object->Update();
    }
}

// 処理概要: 残機を0～最大値へ制限し、HUDへ増減アニメーションを通知する。
// 注意事項: 同じ値になる変更では演出を再発火せず、死亡処理の重複表示を防ぐ。
void StageEditor::ChangePlayerLives(int amount) {
    if (amount == 0) return;
    const int previousLives = playerLives_;
    playerLives_ = std::clamp(playerLives_ + amount, 0, kMaxPlayerLives);
    const int appliedAmount = playerLives_ - previousLives;
    if (appliedAmount == 0) return;

    lifeChangeAmount_ = appliedAmount;
    lifeChangedSlot_ = appliedAmount < 0
        ? playerLives_
        : playerLives_ - 1;
    lifeChangeTimer_ = kLifeChangeDuration;
}

// 処理概要: 分解、収束、リスポーン地点での再構築を約3秒で連続再生する。
// 注意事項: 最後に通常のRespawnPlayerへ戻し、位置・速度・当たり判定を確実に初期化する。
void StageEditor::UpdateRespawnEffect(float deltaTime) {
    if (!respawnEffectActive_) return;
    respawnEffectTimer_ = (std::min)(
        kRespawnEffectDuration, respawnEffectTimer_ + deltaTime);

    // 死亡時の分解を約1秒、復活時の再構築を約1秒延長する。
    constexpr float scatterEnd = 0.88f;
    constexpr float collapseEnd = 1.48f;
    constexpr float assemblyEnd = 2.70f;
    const auto smoothStep = [](float value) {
        const float t = std::clamp(value, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    if (respawnEffectTimer_ >= collapseEnd) {
        // ブロックが消えた瞬間に復帰地点へカメラの追従先だけ移す。
        // プレイヤー本体は演出完了まで描画しない。
        playerPosition_ = playerRespawnPosition_;
        playerPosition_.z = 0.0f;
    }

    for (size_t i = 0; i < respawnEffectBlocks_.size(); ++i) {
        auto& block = respawnEffectBlocks_[i];
        if (!block.object) continue;
        Vector4 color = block.color;
        Vector3 position = respawnEffectOrigin_;
        float scale = 0.14f;
        if (respawnEffectTimer_ < collapseEnd) {
            const bool scattering = respawnEffectTimer_ < scatterEnd;
            const float progress = scattering
                ? smoothStep(respawnEffectTimer_ / scatterEnd)
                : smoothStep((respawnEffectTimer_ - scatterEnd) / (collapseEnd - scatterEnd));
            const float spread = scattering ? progress : 1.0f - progress;
            position.x += block.direction.x * spread * 0.90f;
            position.y += block.direction.y * spread * 0.90f;
            position.z += block.direction.z * spread;
            scale *= scattering ? 0.72f + progress * 0.28f : 1.0f - progress * 0.92f;
            if (!scattering) color.w = 1.0f - progress;
        } else if (respawnEffectTimer_ < assemblyEnd) {
            const float progress = smoothStep(
                (respawnEffectTimer_ - collapseEnd) / (assemblyEnd - collapseEnd));
            position = playerRespawnPosition_;
            position.x += block.assemblyOffset.x * (2.4f - 1.4f * progress);
            position.y += (-1.35f - static_cast<float>(i % 3) * 0.12f) * (1.0f - progress) +
                block.assemblyOffset.y * progress;
            scale = 0.05f + progress * 0.10f;
            color = (i == respawnEffectBlocks_.size() - 1)
                ? Vector4{1.0f, 0.72f, 0.20f, 1.0f}
                : Vector4{0.35f + progress * 0.55f, 0.90f + progress * 0.08f, 1.0f, 1.0f};
        } else {
            const float progress = smoothStep((respawnEffectTimer_ - assemblyEnd) /
                (kRespawnEffectDuration - assemblyEnd));
            position = playerRespawnPosition_;
            position.x += block.assemblyOffset.x * (1.0f - progress);
            position.y += block.assemblyOffset.y * (1.0f - progress);
            scale = 0.15f * (1.0f - progress);
            color = {1.0f, 0.88f + progress * 0.12f, 0.55f + progress * 0.45f, 1.0f - progress};
        }
        const float spin = respawnEffectTimer_ * block.rotationSpeed;
        block.object->SetPosition(position);
        block.object->SetRotation({spin, spin * 0.7f, spin * 0.45f});
        block.object->SetScale({scale, scale, scale});
        block.object->SetColor(color);
        block.object->Update();
    }

    if (respawnEffectTimer_ >= kRespawnEffectDuration) {
        const bool fellOutOfStage = respawnEffectFromFall_;
        respawnEffectActive_ = false;
        if (playerLives_ <= 0) {
            // 最後の分解演出を最後まで見せた後、プレイヤーを復元せず
            // 専用のゲームオーバー画面へ切り替える。
            playerVelocity_ = {};
            playerGrounded_ = false;
            gameOverTimer_ = 0.0f;
            gameOverExitActive_ = false;
            gameOverExitTimer_ = 0.0f;
            runtimeMessage_.clear();
            runtimeMessageTimer_ = 0.0f;
            BeginPrismTransition([this] { gameFlowState_ = GameFlowState::GameOver; });
            return;
        }
        RespawnPlayer(false);
        RestoreDefeatedEnemies();
        playerFlashTimer_ = 0.65f;
        playerDamageCooldown_ = 1.0f;
        ShowRuntimeMessage(
            fellOutOfStage ? "BACK TO CHECKPOINT" : "DAMAGE!  REBUILT",
            1.0f);
    }
}

// 処理概要: StageEditorが担当する「ShowRuntimeMessage」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
void StageEditor::ShowRuntimeMessage(const std::string& message, float seconds) {
    runtimeMessage_ = message;
    runtimeMessageTimer_ = seconds;
}

// 処理概要: 現在の状態を再読込可能な形式で永続化する。
// 注意事項: 保存先と書き込み結果を検証し、失敗を呼び出し側へ伝える。
void StageEditor::SetRespawnFromPlacement(size_t index) {
    playerRespawnPosition_ = GetRuntimePlacementPosition(index);
    playerRespawnPosition_.y += 0.6f;
    playerRespawnPosition_.z = 0.0f;
}

bool StageEditor::SaveProgressAt(size_t placementIndex) {
    if (placementIndex >= placements_.size() || currentFile_.empty()) return false;
    namespace fs = std::filesystem;
    std::error_code error;
    fs::create_directories(fs::path(kProgressSavePath).parent_path(), error);
    if (error) return false;

    nlohmann::json root;
    root["version"] = 1;
    root["stage_file"] = fs::path(currentFile_).generic_string();
    root["stage_name"] = stageName_;
    root["save_point_id"] = placements_[placementIndex].id;
    root["position"] = {playerRespawnPosition_.x, playerRespawnPosition_.y, playerRespawnPosition_.z};
    root["stars"] = collectedStars_;
    root["bubbles"] = collectedBubbles_;
    root["keys"] = keyCount_;
    root["lives"] = playerLives_;
    root["used_save_point_ids"] = nlohmann::json::array();
    for (size_t i=0;i<placements_.size()&&i<runtimeSavePointUsed_.size();++i) {
        if (runtimeSavePointUsed_[i]!=0) {
            root["used_save_point_ids"].push_back(placements_[i].id);
        }
    }
    root["inactive_placement_ids"] = nlohmann::json::array();
    for (size_t i = 0; i < placements_.size() && i < runtimePlacementActive_.size(); ++i) {
        // 倒れた敵の消滅は今回の挑戦だけに適用する。
        const int itemId = placements_[i].itemId;
        if (runtimePlacementActive_[i] == 0 && (itemId < 22 || itemId > 24)) {
            root["inactive_placement_ids"].push_back(placements_[i].id);
        }
    }

    std::ofstream output(kProgressSavePath);
    if (!output) return false;
    output << std::setw(2) << root;
    const bool saved = output.good();
    output.close();
    hasSaveData_ = saved;
    return saved;
}

// 処理概要: 外部データを読み込み、実行時に扱える形式へ変換する。
// 注意事項: 読込失敗時に既存の有効な状態を不必要に破壊しない。
bool StageEditor::LoadSavedProgress() {
    try {
        std::ifstream input(kProgressSavePath);
        if (!input) return false;
        nlohmann::json root;
        input >> root;
        const std::string savedStage = root.value("stage_file", std::string{});
        if (savedStage.empty() || !std::filesystem::exists(savedStage)) return false;
        if (!stageTwoUnlocked_ && std::filesystem::path(savedStage).filename() ==
            std::filesystem::path(kReleaseStages[1].path).filename()) return false;
        if (std::filesystem::path(currentFile_).lexically_normal() !=
            // 処理概要: filesystemが担当する「path」処理を実行する。
            // 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
            std::filesystem::path(savedStage).lexically_normal()) {
            if (!LoadStage(savedStage)) return false;
        }

        auto position = root.value("position", std::vector<float>{});
        if (position.size() != 3) return false;
        playerRespawnPosition_ = {position[0], position[1], 0.0f};
        playerPosition_ = playerRespawnPosition_;
        playerVelocity_ = {};
        collectedStars_ = root.value("stars", 0);
        collectedBubbles_ = root.value("bubbles", 0);
        keyCount_ = root.value("keys", 0);
        playerLives_ = std::clamp(root.value("lives", kMaxPlayerLives), 0, kMaxPlayerLives);

        // コンティニュー後も使用済みセーブポイントを復元し、
        // 過去の地点へ戻って触れてもリスポーン位置が巻き戻らないようにする。
        if (runtimeSavePointUsed_.size()!=placements_.size()) {
            runtimeSavePointUsed_.assign(placements_.size(),0);
        }
        if (root.contains("used_save_point_ids")&&root["used_save_point_ids"].is_array()) {
            for (const auto& value:root["used_save_point_ids"]) {
                const uint32_t id=value.get<uint32_t>();
                for (size_t i=0;i<placements_.size();++i) {
                    if (placements_[i].id!=id||i>=runtimeSavePointUsed_.size()) continue;
                    runtimeSavePointUsed_[i]=1;
                    if (i<objects_.size()&&objects_[i]&&placements_[i].itemId==31) {
                        objects_[i]->SetModel(ModelManager::Load(
                            "Resources/System/PrismSaveFlag", "prism_save_flag_active.obj"));
                        objects_[i]->SetColor({1.0f,1.0f,1.0f,1.0f});
                    }
                    break;
                }
            }
        } else {
            // 旧形式のセーブデータでは、最後に記録した地点だけでも使用済みにする。
            const uint32_t savedPointId=root.value("save_point_id",0u);
            for (size_t i=0;i<placements_.size();++i) {
                if (placements_[i].id==savedPointId&&i<runtimeSavePointUsed_.size()) {
                    runtimeSavePointUsed_[i]=1;
                    if (i<objects_.size()&&objects_[i]&&placements_[i].itemId==31) {
                        objects_[i]->SetModel(ModelManager::Load(
                            "Resources/System/PrismSaveFlag", "prism_save_flag_active.obj"));
                        objects_[i]->SetColor({1.0f,1.0f,1.0f,1.0f});
                    }
                    break;
                }
            }
        }

        if (root.contains("inactive_placement_ids") && root["inactive_placement_ids"].is_array()) {
            for (const auto& value : root["inactive_placement_ids"]) {
                const uint32_t id = value.get<uint32_t>();
                for (size_t i = 0; i < placements_.size(); ++i) {
                    if (placements_[i].id == id && i < runtimePlacementActive_.size()) {
                        runtimePlacementActive_[i] = 0;
                        break;
                    }
                }
            }
        }
        ShowRuntimeMessage("CONTINUE FROM SAVE POINT", 1.6f);
        return true;
    } catch (const std::exception&) {
        hasSaveData_ = false;
        return false;
    }
}

// 処理概要: StageEditorが担当する「RefreshSaveDataAvailability」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
void StageEditor::RefreshSaveDataAvailability() {
    std::error_code error;
    hasSaveData_ = std::filesystem::is_regular_file(kProgressSavePath, error) && !error;
}
// 処理概要: 現在の状態が指定された条件を満たすか判定する。
// 注意事項: 状態を変更せず、判定結果だけを返す。
bool StageEditor::IsRuntimePlacementActive(size_t index) const {
    return index >= runtimePlacementActive_.size() || runtimePlacementActive_[index] != 0;
}

// 処理概要: 外部から必要な状態またはリソース参照を取得する。
// 注意事項: 返す参照やポインターの寿命は所有オブジェクトに従う。
Vector3 StageEditor::GetRuntimePlacementPosition(size_t index) const {
    return index < runtimePlacementPositions_.size() ? runtimePlacementPositions_[index] : placements_[index].position;
}

// 処理概要: 現在の状態が指定された条件を満たすか判定する。
// 注意事項: 状態を変更せず、判定結果だけを返す。
bool StageEditor::IsPlayerOverlappingPlacement(size_t index, float padding) const {
    if (index >= placements_.size() || !IsRuntimePlacementActive(index)) return false;
    const Placement& placement = placements_[index];
    const Vector3 position = GetRuntimePlacementPosition(index);
    const Vector3 halfExtents = GetPlacementHalfExtents(placement);
    const float halfX = halfExtents.x + padding;
    const float halfY = halfExtents.y + padding;
    return std::abs(playerPosition_.x - position.x) < kPlayerHalfSize + halfX &&
        std::abs(playerPosition_.y - position.y) < kPlayerHalfSize + halfY;
}

// 処理概要: フレーム入力と経過時間を反映し、担当する状態を更新する。
// 注意事項: 描画前に呼び出し、前フレームの状態との順序を保つ。
void StageEditor::UpdateRuntimeObjects(float deltaTime) {
    runtimeTime_ += deltaTime;
    runtimeMessageTimer_ = (std::max)(0.0f, runtimeMessageTimer_ - deltaTime);
    doorCooldown_ = (std::max)(0.0f, doorCooldown_ - deltaTime);
    playerFlashTimer_ = (std::max)(0.0f, playerFlashTimer_ - deltaTime);
    playerDamageCooldown_ = (std::max)(0.0f, playerDamageCooldown_ - deltaTime);

    if (runtimePlacementPositions_.size() != placements_.size()) ResetRuntimeState();
    UpdateEnemies(deltaTime);
    for (size_t i = 0; i < placements_.size(); ++i) {
        const Vector3 previousPosition = runtimePlacementPositions_[i];
        const int itemId = placements_[i].itemId;
        float visualOffsetX = 0.0f;
        Vector3 position = ((itemId >= 22 && itemId <= 24) || itemId == 28)
            ? runtimePlacementPositions_[i]
            : placements_[i].position;
        if (placements_[i].itemId == 8) {
            const float amount = 0.5f - 0.5f * std::cos(runtimeTime_ * 1.5f);
            position.x += placements_[i].moveOffset.x * amount;
            position.y += placements_[i].moveOffset.y * amount;
            position.z += placements_[i].moveOffset.z * amount;
            const Vector3 halfExtents = GetPlacementHalfExtents(placements_[i]);
            const float halfX = halfExtents.x;
            const float halfY = halfExtents.y;
            const float oldTop = previousPosition.y + halfY;
            const bool standingOnPlatform =
                std::abs(playerPosition_.x - previousPosition.x) <= kPlayerHalfSize + halfX &&
                std::abs((playerPosition_.y - kPlayerHalfSize) - oldTop) <= 0.08f;
            if (standingOnPlatform) {
                playerPosition_.x += position.x - previousPosition.x;
                playerPosition_.y += position.y - previousPosition.y;
            }
        } else if (itemId == 28) {
            const bool standingOnFloor = playerGrounded_ && supportingFallingFloor_ == i &&
                IsRuntimePlacementActive(i);
            if (i >= runtimeFallingFloors_.size() || !runtimeFallingFloors_[i]) {
                if (runtimeFallingFloors_.size() != placements_.size()) {
                    runtimeFallingFloors_.resize(placements_.size());
                }
                runtimeFallingFloors_[i] = std::make_unique<FallingFloorBehavior>();
            }

            FallingFloorUpdateContext floorContext{};
            floorContext.deltaTime = deltaTime;
            floorContext.runtimeTime = runtimeTime_;
            floorContext.playerStanding = standingOnFloor;
            floorContext.spawnPosition = placements_[i].position;
            floorContext.currentPosition = position;
            const bool wasFalling = runtimeFallingFloors_[i]->GetPhase() == FallingFloorPhase::Falling;
            const FallingFloorUpdateResult floorResult =
                runtimeFallingFloors_[i]->Update(floorContext);
            position = floorResult.position;
            visualOffsetX = floorResult.visualOffsetX;
            runtimePlacementActive_[i] = floorResult.collisionEnabled ? 1 : 0;
            if (floorResult.warningStarted) {
                EmitParticleBurst("floor_chip.obj", position, {0.94f, 0.54f, 0.23f, 1.0f}, 7, 0.95f, 0.09f, 0.55f, 0.55f);
                ShowRuntimeMessage("FLOOR IS FALLING!", 0.8f);
            }
            if (floorResult.fallStarted) {
                Vector3 origin = position;
                origin.z -= 0.35f;
                EmitParticleBurst("floor_chip.obj", origin,
                    {1.0f, 0.64f, 0.30f, 1.0f}, 8, 0.9f, 0.25f, -1.5f, 0.54f);
            }

            // 警告用の横揺れは床の見た目だけに適用し、自機のX座標は動かさない。
            // 1マス幅の穴で自機まで横へ揺らすと、左右の通常床へわずかに食い込み、
            // タイル衝突によって横へ弾き出される原因になる。
            //
            // 実際に床が落下している間はY方向の移動量だけを自機へ加える。
            // 自機が床上に乗り続けている場合は床と一緒に真下へ落ち、
            // 落下ラインを越えた時に通常のリスポーン処理へ移行する。
            if (standingOnFloor && wasFalling) {
                playerPosition_.y += position.y - previousPosition.y;
                if (!floorResult.collisionEnabled) playerGrounded_ = false;
            }
            if (i < objects_.size() && objects_[i]) {
                objects_[i]->SetModel(ModelManager::Load(
                    "Resources/Block/FallingRuin", floorResult.visualFile));
                // 状態色をモデル全体へ乗算せず、手描き調の石材色と亀裂色をそのまま表示する。
                objects_[i]->SetColor({1.0f,1.0f,1.0f,1.0f});
            }
        } else if (itemId == 29 && i < runtimeJumpPadTimers_.size()) {
            constexpr float animationDuration = 0.46f;
            float& timer = runtimeJumpPadTimers_[i];
            timer = (std::max)(0.0f, timer - deltaTime);
            const float elapsed = animationDuration - timer;

            const char* visualFile = "prism_spring_pad_idle.obj";
            if (timer > 0.0f) {
                // 着地直後に一度沈み、その後すばやく上へ伸びてから通常形状へ戻す。
                visualFile = elapsed < 0.09f
                    ? "prism_spring_pad_compressed.obj"
                    : (elapsed < 0.25f ? "prism_spring_pad_launch.obj" : "prism_spring_pad_idle.obj");
            } else {
                // 待機中も発光コアが呼吸しているように、ごく小さく上下させる。
                position.y += std::sin(runtimeTime_ * 3.2f + static_cast<float>(i) * 0.61f) * 0.008f;
            }
            if (i < objects_.size() && objects_[i]) {
                objects_[i]->SetModel(ModelManager::Load("Resources/Gimmick/PrismSpringPad", visualFile));
                objects_[i]->SetColor({1.0f,1.0f,1.0f,1.0f});
            }
        } else if (itemId == 31) {
            const bool used = i < runtimeSavePointUsed_.size() && runtimeSavePointUsed_[i] != 0;
            const char* visualFile = used
                ? "prism_save_flag_active.obj"
                : "prism_save_flag_inactive.obj";
            if (i < objects_.size() && objects_[i]) {
                objects_[i]->SetModel(ModelManager::Load("Resources/System/PrismSaveFlag", visualFile));
                objects_[i]->SetColor({1.0f,1.0f,1.0f,1.0f});
            }
        }
        runtimePlacementPositions_[i] = position;
        if (i < objects_.size() && objects_[i]) {
            Vector3 visualPosition = position;
            visualPosition.x += visualOffsetX;
            ApplyPlacementVisualTransform(objects_[i].get(), placements_[i], visualPosition);
            if (i < runtimeEnemyBehaviors_.size() && runtimeEnemyBehaviors_[i] &&
                runtimeEnemyBehaviors_[i]->UsesFacingRotation()) {
                Vector3 rotation = GetPlacementModelRotation(placements_[i]);
                rotation.y += runtimeEnemyBehaviors_[i]->GetFacingAngle();
                objects_[i]->SetRotation(rotation);
            }
        }
    }

    if (playerObject_) {
        const Vector4 color = goalReached_
            ? Vector4{1.0f,0.82f,0.34f,1.0f}
            : (playerFlashTimer_ > 0.0f
                ? Vector4{1.0f,0.28f,0.24f,1.0f}
                : (!playerGrounded_ && playerVelocity_.y > 0.1f
                    ? Vector4{0.82f,0.68f,1.0f,1.0f}
                    : (airDashReadyFlash_ > 0.0f
                        ? Vector4{0.66f,1.0f,1.0f,1.0f}
                        : Vector4{1.0f,1.0f,1.0f,1.0f})));
        playerObject_->SetColor(color);
    }
}

// 処理概要: 現在の状態が指定された条件を満たすか判定する。
// 注意事項: 状態を変更せず、判定結果だけを返す。
bool StageEditor::IsPlacementBlocked(const Vector3& position, float halfX, float halfY) const {
    constexpr float inset = 0.01f;
    const int minX = static_cast<int>(std::floor((position.x - halfX + inset) / kTileWorldSize));
    const int maxX = static_cast<int>(std::floor((position.x + halfX - inset) / kTileWorldSize));
    const int minY = static_cast<int>(std::floor((position.y - halfY + inset) / kTileWorldSize));
    const int maxY = static_cast<int>(std::floor((position.y + halfY - inset) / kTileWorldSize));
    for (int y = minY; y <= maxY; ++y) {
        for (int x = minX; x <= maxX; ++x) {
            if (IsCollisionSolid(x, y)) return true;
        }
    }
    return false;
}

// 処理概要: フレーム入力と経過時間を反映し、担当する状態を更新する。
// 注意事項: 描画前に呼び出し、前フレームの状態との順序を保つ。
void StageEditor::UpdateEnemies(float deltaTime) {
    if (goalReached_) return;
    if (runtimeEnemyBehaviors_.size() != placements_.size()) {
        runtimeEnemyBehaviors_.clear();
        runtimeEnemyBehaviors_.resize(placements_.size());
        for (size_t i = 0; i < placements_.size(); ++i) {
            runtimeEnemyBehaviors_[i] = CreateEnemyBehavior(
                placements_[i].itemId, (i % 2 == 0) ? 1.0f : -1.0f);
        }
    }

    for (size_t i = 0; i < placements_.size(); ++i) {
        const Placement& placement = placements_[i];
        if (i >= runtimeEnemyBehaviors_.size() || !runtimeEnemyBehaviors_[i] ||
            !IsRuntimePlacementActive(i)) continue;

        EnemyUpdateContext context{};
        context.tuning = enemyTuning_;
        context.deltaTime = deltaTime;
        context.runtimeTime = runtimeTime_;
        context.tileWorldSize = kTileWorldSize;
        context.placementIndex = i;
        context.spawnPosition = placement.position;
        context.currentPosition = runtimePlacementPositions_[i];
        context.halfExtents = GetPlacementHalfExtents(placement);
        context.playerPosition = playerPosition_;
        context.isBlocked = [this](const Vector3& position, float halfX, float halfY) {
            return IsPlacementBlocked(position, halfX, halfY);
        };
        context.findStandingHeight = [this, halfY = context.halfExtents.y]
            (float x, float minY, float maxY) -> std::optional<float> {
            const int gridX = static_cast<int>(std::floor(x / kTileWorldSize));
            if (gridX < 0 || gridX >= stageWidth_) return std::nullopt;

            std::optional<float> highest;
            const auto consider = [&](float centerY) {
                if (centerY >= minY && centerY <= maxY && (!highest || centerY > *highest)) {
                    highest = centerY;
                }
            };
            // 通常の床では、従来どおりタイルの中心に敵の高さを合わせる。
            const float tileOffset = (std::max)(halfY, kTileWorldSize * 0.5f);
            const int firstRow = (std::max)(0, static_cast<int>(
                std::ceil((minY - tileOffset) / kTileWorldSize)) - 1);
            const int lastRow = (std::min)(stageHeight_ - 1, static_cast<int>(
                std::floor((maxY - tileOffset) / kTileWorldSize)) - 1);
            for (int y = firstRow; y <= lastRow; ++y) {
                if (IsCollisionSolid(gridX, y)) consider((y + 1) * kTileWorldSize + tileOffset);
            }

            // 崩れる床はタイルではないため、実行中の位置と衝突状態を調べる。
            for (size_t floor = 0; floor < placements_.size(); ++floor) {
                if (placements_[floor].itemId != 28 || !IsRuntimePlacementActive(floor) ||
                    floor >= runtimeFallingFloors_.size() || !runtimeFallingFloors_[floor] ||
                    !runtimeFallingFloors_[floor]->IsCollisionEnabled()) continue;
                const float halfX = GetPlacementHalfExtents(placements_[floor]).x;
                if (std::abs(x - GetRuntimePlacementPosition(floor).x) <= halfX) {
                    consider(GetFallingFloorTop(floor) + halfY + 0.001f);
                }
            }
            return highest;
        };

        const EnemyUpdateResult result = runtimeEnemyBehaviors_[i]->Update(context);
        runtimePlacementPositions_[i] = result.position;
        if (result.fellOutOfStage) {
            runtimePlacementActive_[i] = 0;
            runtimePlacementTouching_[i] = 0;
            continue;
        }
        if (result.alertStarted) ShowRuntimeMessage("CHASER ALERT!", 0.8f);
        if (result.hasColorOverride && i < objects_.size() && objects_[i]) {
            objects_[i]->SetColor(result.color);
        }
    }
}

// 処理概要: 現在の状態が指定された条件を満たすか判定する。
// 注意事項: 状態を変更せず、判定結果だけを返す。
bool StageEditor::IsCollisionSolid(int gridX, int gridY) const {
    // 左右の範囲外だけは見えない壁として扱い、ステージ外へ横方向に
    // 出られないようにする。
    if (gridX < 0 || gridX >= stageWidth_) return true;

    // 上下の範囲外には衝突を置かない。
    // 特にgridY < 0をSolidにすると、穴へ落ちた自機がY=0付近の
    // 「見えない床」に着地してしまい、落下復帰ラインへ到達できない。
    if (gridY < 0 || gridY >= stageHeight_) return false;

    // 崩れる床は配置オブジェクトとして独自の当たり判定を持つ。
    // 古いステージデータには、崩れる床と同じセルに通常床タイルが残っているものがあり、
    // 崩れる床だけが消えた後も通常床の判定が「透明な床」として残ってしまう。
    // 崩れる床が置かれたセルでは下地タイルを常に無視し、床の状態は配置物側だけで管理する。
    for (const Placement& placement : placements_) {
        if (placement.itemId != 28) continue;
        const int floorGridX = static_cast<int>(std::floor(placement.position.x / kTileWorldSize));
        const int floorGridY = static_cast<int>(std::floor(placement.position.y / kTileWorldSize));
        if (floorGridX == gridX && floorGridY == gridY) return false;
    }

    return GetTileCollisionType(gridX, gridY) == TileCollisionType::Solid;
}

// 処理概要: StageEditorが担当する「MovePlayerHorizontal」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
void StageEditor::MovePlayerHorizontal(float amount) {
    if (amount == 0.0f) return;
    constexpr float epsilon = 0.001f;
    float targetX = playerPosition_.x + amount;
    const float bottom = playerPosition_.y - kPlayerHalfSize + epsilon;
    const float top = playerPosition_.y + kPlayerHalfSize - epsilon;
    const int minY = static_cast<int>(std::floor(bottom / kTileWorldSize));
    const int maxY = static_cast<int>(std::floor(top / kTileWorldSize));
    const int tileX = static_cast<int>(std::floor(
        (targetX + (amount > 0.0f ? kPlayerTileHalfWidth : -kPlayerTileHalfWidth)) / kTileWorldSize));
    for (int y = minY; y <= maxY; ++y) {
        if (!IsCollisionSolid(tileX, y)) continue;
        targetX = amount > 0.0f
            ? tileX * kTileWorldSize - kPlayerTileHalfWidth - epsilon
            : (tileX + 1) * kTileWorldSize + kPlayerTileHalfWidth + epsilon;
        playerVelocity_.x = 0.0f;
        break;
    }
    playerPosition_.x = targetX;
}

// 処理概要: StageEditorが担当する「MovePlayerVertical」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
void StageEditor::MovePlayerVertical(float amount) {
    if (amount == 0.0f) return;
    constexpr float epsilon = 0.001f;
    float targetY = playerPosition_.y + amount;
    const float left = playerPosition_.x - kPlayerTileHalfWidth + epsilon;
    const float right = playerPosition_.x + kPlayerTileHalfWidth - epsilon;
    const int minX = static_cast<int>(std::floor(left / kTileWorldSize));
    const int maxX = static_cast<int>(std::floor(right / kTileWorldSize));
    const int tileY = static_cast<int>(std::floor(
        (targetY + (amount > 0.0f ? kPlayerHalfSize : -kPlayerHalfSize)) / kTileWorldSize));
    for (int x = minX; x <= maxX; ++x) {
        if (!IsCollisionSolid(x, tileY)) continue;
        targetY = amount > 0.0f
            ? tileY * kTileWorldSize - kPlayerHalfSize - epsilon
            : (tileY + 1) * kTileWorldSize + kPlayerHalfSize + epsilon;
        if (amount < 0.0f) playerGrounded_ = true;
        playerVelocity_.y = 0.0f;
        break;
    }
    playerPosition_.y = targetY;
}

// 処理概要: StageEditorが担当する「ResolvePlacedSolidCollisions」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
float StageEditor::GetFallingFloorTop(size_t index) const {
    constexpr float fallingFloorMeshTop = 0.15f;
    const auto& placement = placements_[index];
    return GetPlacementModelPosition(placement, GetRuntimePlacementPosition(index)).y +
        fallingFloorMeshTop * GetPlacementModelScale(placement).y;
}

void StageEditor::ResolvePlacedSolidCollisions(float previousPlayerBottom) {
    constexpr float epsilon = 0.001f;
    for (size_t i = 0; i < placements_.size(); ++i) {
        if (!IsRuntimePlacementActive(i)) continue;
        const int itemId = placements_[i].itemId;
        if (itemId != 4 && itemId != 5 && itemId != 8 && itemId != 9 && itemId != 10 &&
            itemId != 28 && itemId != 29 && itemId != 30) continue;

        if (itemId == 28) {
            // 崩れる床には通常の箱型押し出しを使わず、上面だけの一方向床判定を使う。
            // これにより、床の横端や揺れに触れても自機が左右へ弾かれず、
            // 下側から接触した場合にも床へ挟まらない。
            if (i >= runtimeFallingFloors_.size() || !runtimeFallingFloors_[i] ||
                !runtimeFallingFloors_[i]->IsCollisionEnabled()) {
                // 画面下へ落ちて消滅した後は完全に当たり判定をなくす。
                continue;
            }

            const Vector3 floorPosition = GetRuntimePlacementPosition(i);
            const Vector3 floorHalfExtents = GetPlacementHalfExtents(placements_[i]);
            const float floorHalfX = floorHalfExtents.x;
            // 薄い板のOBJ上面を着地面にする。タイルと同じ高さに補正しない。
            const float floorTop = GetFallingFloorTop(i);
            const float playerBottom = playerPosition_.y - kPlayerHalfSize;
            const bool overlapsHorizontally =
                std::abs(playerPosition_.x - floorPosition.x) < kPlayerTileHalfWidth + floorHalfX;
            const bool crossedTopSurface =
                previousPlayerBottom >= floorTop - 0.02f && playerBottom <= floorTop + 0.003f;

            if (!playerGrounded_ && overlapsHorizontally && crossedTopSurface &&
                playerVelocity_.y <= 0.0f) {
                // 上から降りてきた時だけ床上面へ着地させる。
                playerPosition_.y = floorTop + kPlayerHalfSize + epsilon;
                playerVelocity_.y = 0.0f;
                playerGrounded_ = true;
                supportingFallingFloor_ = i;
            }
            continue;
        }

        if (!IsPlayerOverlappingPlacement(i)) continue;

        const Vector3 position = GetRuntimePlacementPosition(i);
        const Vector3 halfExtents = GetPlacementHalfExtents(placements_[i]);
        const float halfX = halfExtents.x;
        const float halfY = halfExtents.y;
        const float dx = playerPosition_.x - position.x;
        const float dy = playerPosition_.y - position.y;
        const float penetrationX = kPlayerHalfSize + halfX - std::abs(dx);
        const float penetrationY = kPlayerHalfSize + halfY - std::abs(dy);

        if (penetrationY <= penetrationX) {
            if (dy >= 0.0f) {
                playerPosition_.y += penetrationY + epsilon;
                playerGrounded_ = true;
                supportingFallingFloor_ = static_cast<size_t>(-1);
            } else {
                playerPosition_.y -= penetrationY + epsilon;
            }
            playerVelocity_.y = 0.0f;
        } else {
            playerPosition_.x += dx >= 0.0f ? penetrationX + epsilon : -penetrationX - epsilon;
            playerVelocity_.x = 0.0f;
        }
    }
}

// 処理概要: フレーム入力と経過時間を反映し、担当する状態を更新する。
// 注意事項: 描画前に呼び出し、前フレームの状態との順序を保つ。
void StageEditor::TryStompEnemy(float previousPlayerBottom) {
    const float bottom = playerPosition_.y - kPlayerHalfSize;
    if (playerVelocity_.y >= 0.0f || bottom >= previousPlayerBottom) return;

    // 足裏が上面を横切った敵のうち、最初に当たる（最も高い）敵だけを踏む。
    size_t target = placements_.size();
    float targetTop = bottom - 0.001f;
    for (size_t i = 0; i < placements_.size(); ++i) {
        const int itemId = placements_[i].itemId;
        if (itemId < 22 || itemId > 24 || !IsRuntimePlacementActive(i)) continue;
        const Vector3 position = GetRuntimePlacementPosition(i);
        const Vector3 half = GetPlacementHalfExtents(placements_[i]);
        const float top = position.y + half.y;
        if (top <= targetTop || top > previousPlayerBottom + 0.015f) continue;
        if (std::abs(playerPosition_.x - position.x) >= kPlayerTileHalfWidth + half.x - 0.02f) continue;
        target = i;
        targetTop = top;
    }
    if (target == placements_.size()) return;

    runtimePlacementActive_[target] = 0;
    runtimePlacementTouching_[target] = 0;
    playerPosition_.y = targetTop + kPlayerHalfSize + 0.005f;
    playerVelocity_.y = playerTuning_.jumpSpeed * 0.86f;
    playerGrounded_ = false;
    playerJumpBoostTime_ = 0.0f;
    playerVerticalJump_ = false;
    if (airDashUsed_) airDashReadyFlash_ = 0.16f;
    airDashUsed_ = false;
    airDashFrames_ = 0;
    EmitParticleBurst("jump_streak.obj", {playerPosition_.x, targetTop, -0.35f},
        {0.66f, 0.95f, 1.0f, 1.0f}, 10, 0.65f, 0.32f, 1.5f, 0.45f);
    ShowRuntimeMessage("STOMP!", 0.7f);
}

void StageEditor::UpdateGimmickCollisions(Input* input, float deltaTime) {
    const bool enterDoor = input &&
        (input->PushKey(DIK_W) || input->PushKey(DIK_UP) || input->GetLeftStickY() > 0.5f);

    for (size_t i = 0; i < placements_.size(); ++i) {
        if (!IsRuntimePlacementActive(i)) continue;
        const int itemId = placements_[i].itemId;
        const bool touching = IsPlayerOverlappingPlacement(i, 0.04f);
        const bool wasTouching = i < runtimePlacementTouching_.size() && runtimePlacementTouching_[i] != 0;
        if (i < runtimePlacementTouching_.size()) runtimePlacementTouching_[i] = touching ? 1 : 0;
        if (!touching) continue;

        switch (itemId) {
        case 9: // Prism Locked Door
            if (keyCount_ > 0) {
                --keyCount_;
                runtimePlacementActive_[i] = 0;
                EmitParticleBurst("unlock_sliver.obj", GetRuntimePlacementPosition(i),
                    {1.0f, 0.65f, 0.20f, 1.0f}, 10, 1.5f, 0.12f, 0.75f, 0.75f);
                ShowRuntimeMessage("LOCKED DOOR OPEN", 1.2f);
            } else if (!wasTouching) {
                ShowRuntimeMessage("A KEY IS REQUIRED", 1.2f);
            }
            break;
        case 15: // Star
            runtimePlacementActive_[i] = 0;
            ++collectedStars_;
            ShowRuntimeMessage("STAR GET!", 1.2f);
            break;
        case 16: // Bubble
            runtimePlacementActive_[i] = 0;
            ++collectedBubbles_;
            ShowRuntimeMessage("BUBBLE GET!", 1.2f);
            break;
        case 17: // Goal
            if (!goalReached_) {
                goalReached_ = true;
                playerVelocity_ = {};
                goalFireworkOrigin_ = GetRuntimePlacementPosition(i);
                goalFireworkPlacement_ = i;
                goalEntryStart_ = playerPosition_;
                if (i < objects_.size() && objects_[i]) {
                    objects_[i]->SetModel(ModelManager::Find(
                        "Resources/Goal/PrismBeacon/prism_beacon_frame.obj"));
                }
                goalFireworkOrigin_.y += GetPlacementHalfExtents(placements_[i]).y;
                goalFireworkTime_ = 0.0f;
                goalFireworkCue_ = 0;
                UpdateGoalEntry();
                Vector3 crest = goalFireworkOrigin_;
                crest.z -= 0.35f;
                EmitParticleBurst("goal_firework.obj", crest,
                    {1.0f, 0.90f, 0.42f, 1.0f}, 14, 2.6f, 0.48f, 0.55f, 0.54f);
                runtimeMessage_.clear();
                runtimeMessageTimer_ = 0.0f;
            }
            return;
        case 18: // Door
            if (enterDoor && doorCooldown_ <= 0.0f) {
                for (size_t destination = 0; destination < placements_.size(); ++destination) {
                    if (destination == i || placements_[destination].itemId != 18 ||
                        placements_[destination].variant != placements_[i].variant) continue;
                    playerPosition_ = GetRuntimePlacementPosition(destination);
                    playerPosition_.z = 0.0f;
                    playerVelocity_ = {};
                    doorCooldown_ = 0.75f;
                    ShowRuntimeMessage("DOOR WARP", 1.0f);
                    break;
                }
            } else if (!wasTouching && doorCooldown_ <= 0.0f) {
                ShowRuntimeMessage("UP: ENTER DOOR", 1.0f);
            }
            break;
        case 19: // P Switch
            if (!wasTouching) {
                pSwitchActive_ = !pSwitchActive_;
                if (i < objects_.size() && objects_[i]) {
                    objects_[i]->SetColor(pSwitchActive_
                        ? Vector4{0.2f,1.0f,0.35f,1.0f}
                        : Vector4{0.15f,0.45f,0.95f,1.0f});
                }
                for (size_t block = 0; block < placements_.size(); ++block) {
                    if (placements_[block].variant != placements_[i].variant) continue;
                    if (placements_[block].itemId == 4) runtimePlacementActive_[block] = pSwitchActive_ ? 0 : 1;
                    if (placements_[block].itemId == 5) runtimePlacementActive_[block] = pSwitchActive_ ? 1 : 0;
                }
                ShowRuntimeMessage(pSwitchActive_ ? "P SWITCH: ON" : "P SWITCH: OFF", 1.2f);
            }
            break;
        case 20: // Key
            runtimePlacementActive_[i] = 0;
            ++keyCount_;
            ShowRuntimeMessage("KEY GET!", 1.2f);
            EmitParticleBurst("key_glint.obj", GetRuntimePlacementPosition(i),
                {1.0f, 0.80f, 0.20f, 1.0f}, 9, 1.35f, 0.10f, 0.7f, 0.65f);
            break;
        case 21: // On/Off Switch
            if (!wasTouching) {
                onOffActive_ = !onOffActive_;
                if (i < objects_.size() && objects_[i]) {
                    objects_[i]->SetColor(onOffActive_
                        ? Vector4{0.95f,0.2f,0.2f,1.0f}
                        : Vector4{0.2f,0.45f,0.95f,1.0f});
                }
                ShowRuntimeMessage(onOffActive_ ? "ON BLOCKS ACTIVE" : "OFF BLOCKS ACTIVE", 1.2f);
            }
            break;
        case 22: // Enemy Walker
        case 23: // Enemy Flyer
        case 24: // Enemy Chaser
        case 27: // Spike
            // Ignore hazards briefly after respawning. Without this guard an
            // enemy overlapping the checkpoint could immediately damage the
            // player again on every frame.
            if (playerDamageCooldown_ <= 0.0f) BeginRespawnEffect(false);
            return;
        case 29: { // Jump Pad
            const Vector3 padPosition = GetRuntimePlacementPosition(i);
            const float padHalfY = GetPlacementHalfExtents(placements_[i]).y;
            const float padTop = padPosition.y + padHalfY;
            const float playerBottom = playerPosition_.y - kPlayerHalfSize;
            const float previousPlayerBottom = playerBottom - playerVelocity_.y * deltaTime;
            const bool overlapsPadWidth =
                std::abs(playerPosition_.x - padPosition.x) <
                kPlayerHalfSize + GetPlacementHalfExtents(placements_[i]).x - 0.02f;
            const bool standingOnTop =
                std::abs(playerBottom - padTop) <= 0.06f &&
                overlapsPadWidth;
            const bool crossedTopSurface =
                overlapsPadWidth &&
                previousPlayerBottom >= padTop - 0.02f &&
                playerBottom <= padTop + 0.06f &&
                playerPosition_.y >= padPosition.y;
            const bool ready = i >= runtimeJumpPadTimers_.size() ||
                runtimeJumpPadTimers_[i] <= 0.0f;

            // 側面は通常の固体衝突で止め、上面へ着地した足元だけを発動条件にする。
            // 中心座標だけで判定すると横から入った時にも高さ次第で誤発動するため、
            // パッド上面とプレイヤーの足元の距離を直接比較する。
            if ((standingOnTop || crossedTopSurface) && ready && playerVelocity_.y <= 0.0f) {
                playerPosition_.y = padTop + kPlayerHalfSize + 0.001f;
                playerVelocity_.y = playerTuning_.jumpSpeed * 1.55f;
                playerGrounded_ = false;
                if (i < runtimeJumpPadTimers_.size()) {
                    runtimeJumpPadTimers_[i] = 0.46f;
                }
                ShowRuntimeMessage("JUMP PAD!", 0.7f);
                EmitParticleBurst("spring_streak.obj", {padPosition.x, padTop, padPosition.z},
                    {0.28f, 0.94f, 1.0f, 1.0f}, 10, 1.15f, 0.11f, 1.85f, 0.65f);
            }
            break;
        }
        case 30: { // Conveyor Floor
            const Vector3 conveyorPosition = GetRuntimePlacementPosition(i);
            const float conveyorHalfY = GetPlacementHalfExtents(placements_[i]).y;
            const float playerBottom = playerPosition_.y - kPlayerHalfSize;
            const float conveyorTop = conveyorPosition.y + conveyorHalfY;
            // Only carry a player standing on the upper face. Side contact must
            // not pull the player through a wall or across the underside.
            if (playerVelocity_.y <= 0.0f && std::abs(playerBottom - conveyorTop) <= 0.12f) {
                const float direction = placements_[i].variant < 0 ? -1.0f : 1.0f;
                MovePlayerHorizontal(direction * 3.0f * deltaTime);
                if (!wasTouching) ShowRuntimeMessage(direction < 0.0f ? "CONVEYOR: LEFT" : "CONVEYOR: RIGHT", 0.8f);
            }
            break;
        }
        case 31: // Save Point
            if (!wasTouching && i < runtimeSavePointUsed_.size() && runtimeSavePointUsed_[i] == 0) {
                SetRespawnFromPlacement(i);
                // SaveProgressAt()が現在地点も使用済みとしてJSONへ書けるよう、
                // 保存処理の前にフラグを立てる。保存失敗時は再試行できるよう戻す。
                runtimeSavePointUsed_[i] = 1;
                if (SaveProgressAt(i)) {
                    EmitParticleBurst("save_prism.obj", GetRuntimePlacementPosition(i),
                        {0.30f, 1.0f, 0.52f, 1.0f}, 10, 1.3f, 0.11f, 1.0f, 0.85f);
                    ShowRuntimeMessage("GAME SAVED!", 1.5f);
                } else {
                    runtimeSavePointUsed_[i] = 0;
                    ShowRuntimeMessage("SAVE FAILED", 1.5f);
                }
            }
            break;        default:
            break;
        }
    }
}

// 処理概要: フレーム入力と経過時間を反映し、担当する状態を更新する。
// 注意事項: 描画前に呼び出し、前フレームの状態との順序を保つ。
void StageEditor::UpdatePlayerFacingVisual(float moveInput, float deltaTime) {
    constexpr float inputThreshold = 0.15f;
    if (std::abs(moveInput) > inputThreshold) {
        const int requestedDirection = moveInput > 0.0f ? 1 : -1;
        if (requestedDirection != playerFacingTarget_) {
            playerFacingTarget_ = requestedDirection;
            playerTurnStartAngle_ = playerFacingAngle_;
            playerTurnTargetAngle_ = requestedDirection > 0
                ? 0.0f
                : 3.14159265358979323846f;
            playerTurnTimer_ = 0.0f;
        }
    }

    if (playerFacingDirection_ == playerFacingTarget_ &&
        playerTurnTimer_ >= kPlayerTurnDuration) {
        playerFacingAngle_ = playerTurnTargetAngle_;
        playerTurnLean_ = 0.0f;
        return;
    }

    playerTurnTimer_ = (std::min)(playerTurnTimer_ + deltaTime, kPlayerTurnDuration);
    const float progress = std::clamp(playerTurnTimer_ / kPlayerTurnDuration, 0.0f, 1.0f);
    const auto smoothStep = [](float value) {
        value = std::clamp(value, 0.0f, 1.0f);
        return value * value * (3.0f - 2.0f * value);
    };

    const float eased = smoothStep(progress);
    playerFacingAngle_ = playerTurnStartAngle_ +
        (playerTurnTargetAngle_ - playerTurnStartAngle_) * eased;
    // 方向転換中に進行方向へわずかに身体を倒し、機械的な回転を和らげる。
    playerTurnLean_ = -static_cast<float>(playerFacingTarget_) *
        std::sin(progress * 3.14159265358979323846f) * 0.045f;

    if (progress >= 1.0f) {
        playerFacingDirection_ = playerFacingTarget_;
        playerFacingAngle_ = playerTurnTargetAngle_;
        playerTurnLean_ = 0.0f;
    }
}

void StageEditor::UpdatePlayerMotionVisual(float horizontalDistance, bool landed,
    bool dashing, bool climbing, float deltaTime) {
    constexpr float landingDuration = 0.17f;
    playerLandingTime_ = landed ? landingDuration :
        (std::max)(0.0f, playerLandingTime_ - deltaTime);

    float bob = 0.0f;
    float lean = 0.0f;
    float stretch = 0.0f;
    Model* pose = playerIdleModel_;
    if (playerGrounded_) {
        const float distance = std::abs(horizontalDistance);
        const float stride = std::clamp(distance / (playerTuning_.moveSpeed * deltaTime), 0.0f, 1.0f);
        playerStepPhase_ = std::fmod(playerStepPhase_ + distance * 4.5f, 2.0f * kPi);
        const float step = std::sin(playerStepPhase_);
        bob = std::abs(step) * 0.045f * stride;
        lean = step * 0.045f * stride;
        stretch = -0.09f * (playerLandingTime_ / landingDuration);
        bob *= 1.0f - playerLandingTime_ / landingDuration;
        if (playerLandingTime_ > 0.085f) {
            pose = playerLandModel_;
        } else if (stride > 0.12f) {
            const int frame = static_cast<int>(
                playerStepPhase_ * kPlayerWalkPoseCount / (2.0f * kPi)) % kPlayerWalkPoseCount;
            pose = playerWalkModels_[frame];
        }
    } else if (dashing) {
        pose = playerJumpModel_;
        lean = -airDashDirection_ * 0.26f;
        stretch = -0.08f;
    } else if (!climbing) {
        const float rise = std::clamp(playerVelocity_.y / playerTuning_.jumpSpeed, -1.0f, 1.0f);
        const bool boosting = playerJumpBoostTime_ > 0.0f && playerVelocity_.y > 0.0f;
        pose = playerVelocity_.y > -0.6f
            ? (playerVerticalJump_ ? playerVerticalJumpModel_ : playerJumpModel_)
            : playerFallModel_;
        if (boosting) {
            const bool opening = playerJumpBoostTime_ > 0.09f;
            pose = playerVerticalJump_
                ? (opening ? playerVerticalBoostModel_ : playerVerticalMidModel_)
                : (opening ? playerJumpBoostModel_ : playerJumpMidModel_);
        }
        stretch = rise >= 0.0f ? rise * 0.065f : rise * 0.025f;
        lean = playerVerticalJump_ ? 0.0f : -static_cast<float>(playerFacingTarget_) * rise * 0.085f;
        if (boosting) {
            if (!playerVerticalJump_) lean -= static_cast<float>(playerFacingTarget_) *
                0.055f * (playerJumpBoostTime_ / 0.21f);
            // 開いたノズルが上昇中の自機に追従し、光は発生地点に軌跡を残す。
            const float remaining = playerJumpBoostTime_;
            constexpr float interval = 0.05f;
            if (remaining >= 0.20f ||
                static_cast<int>(remaining / interval) !=
                    static_cast<int>((remaining - deltaTime) / interval)) {
                const float facing = static_cast<float>(playerFacingTarget_);
                const Vector3 nozzle{playerPosition_.x - facing * 0.42f,
                    playerPosition_.y + 0.015f, playerPosition_.z - 0.30f};
                const size_t first = titleStartParticles_.size();
                EmitParticleBurst("spring_streak.obj", nozzle,
                    {0.51f, 0.88f, 1.0f, 1.0f}, 3, 0.0f, 0.25f, 0.0f, 0.23f);
                for (size_t i = first; i < titleStartParticles_.size(); ++i) {
                    auto& particle = titleStartParticles_[i];
                    const float lane = static_cast<float>(i - first) - 1.0f;
                    particle.velocity = {-facing * (1.85f + lane * 0.34f),
                        -3.05f + lane * 0.36f, 0.0f};
                    if (lane == 0.0f) particle.color = {0.95f, 1.0f, 1.0f, 1.0f};
                }
            }
        }
    }
    if (pose && playerObject_->GetModel() != pose) playerObject_->SetModel(pose);
    playerJumpBoostTime_ = (std::max)(0.0f, playerJumpBoostTime_ - deltaTime);
    const float blend = 1.0f - std::exp(-26.0f * deltaTime);
    playerMotionBob_ += (bob - playerMotionBob_) * blend;
    playerMotionLean_ += (lean - playerMotionLean_) * blend;
    playerMotionStretch_ += (stretch - playerMotionStretch_) * (landed ? 1.0f : blend);
}

void StageEditor::ApplyPlayerVisualTransform() {
    if (!playerObject_) return;
    // 描画だけに適用。接地中の伸縮は足元を基準にする。
    Vector3 position = playerPosition_;
    position.y += playerMotionBob_ + (playerGrounded_ ? kPlayerHalfSize * playerMotionStretch_ : 0.0f);
    playerObject_->SetPosition(position);
    playerObject_->SetRotation({0.0f, playerFacingAngle_, playerTurnLean_ + playerMotionLean_});
    const float width = 1.0f - 0.48f * playerMotionStretch_;
    playerObject_->SetScale({width, 1.0f + playerMotionStretch_, width});
    playerObject_->Update();
}

void StageEditor::EmitAirDashTrail() {
    constexpr Vector4 colors[] = {
        {1.0f, 0.27f, 0.48f, 1.0f}, {1.0f, 0.75f, 0.18f, 1.0f},
        {0.35f, 1.0f, 0.46f, 1.0f}, {0.19f, 0.87f, 1.0f, 1.0f},
        {0.62f, 0.41f, 1.0f, 1.0f}
    };
    EmitParticleBurst("dash_streak.obj", {playerPosition_.x - airDashDirection_ * 0.32f,
        playerPosition_.y, playerPosition_.z - 0.12f},
        colors[((playerTuning_.airDashFrames - airDashFrames_) / 2) % std::size(colors)],
        3, 0.45f, 0.09f, 0.16f, 0.30f);
}

void StageEditor::UpdateGoalEntry() {
    if (goalFireworkPlacement_ >= placements_.size()) return;
    const Placement& goal = placements_[goalFireworkPlacement_];
    const Vector3 center = GetPlacementModelPosition(goal, GetRuntimePlacementPosition(goalFireworkPlacement_));
    const Vector3 size = GetPlacementModelScale(goal);
    const float yaw = GetPlacementModelRotation(goal).y;
    const float c = std::cos(yaw), s = std::sin(yaw);
    const auto world = [&](float x, float y, float z) {
        return Vector3{center.x + x*c + z*s, center.y + y, center.z - x*s + z*c};
    };
    const auto ease = [](float x) {
        const float t = std::clamp(x, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    const float open = ease((goalFireworkTime_ - 0.25f) / 0.48f);
    if (goalDoorObject_) {
        goalDoorObject_->SetPosition(world(0.29f*size.x, 0.0f, -0.24f*size.z));
        goalDoorObject_->SetScale(size);
        goalDoorObject_->SetRotation({0.0f, yaw + open * 1.58f, 0.0f});
        goalDoorObject_->Update();
    }
    if (!playerObject_) return;
    if (playerObject_->GetModel() != playerIdleModel_) playerObject_->SetModel(playerIdleModel_);
    const float approach = ease(goalFireworkTime_ / 0.32f);
    const float enter = ease((goalFireworkTime_ - 0.75f) / 0.67f);
    const Vector3 target = world(0.0f, -0.29f*size.y + kPlayerHalfSize,
        (-0.62f + enter * 0.94f) * size.z);
    const Vector3 position{
        goalEntryStart_.x + (target.x - goalEntryStart_.x) * approach,
        goalEntryStart_.y + (target.y - goalEntryStart_.y) * approach,
        goalEntryStart_.z + (target.z - goalEntryStart_.z) * approach};
    const float bob = std::sin(goalFireworkTime_ * 39.0f) *
        ((approach < 1.0f || (enter > 0.0f && enter < 1.0f)) ? 0.038f : 0.0f);
    playerObject_->SetPosition({position.x, position.y + bob, position.z});
    playerObject_->SetRotation({0.0f, playerFacingAngle_ + 1.57f * approach, 0.0f});
    const float scale = 1.0f - 0.30f * enter;
    playerObject_->SetScale({scale, scale, scale});
    playerObject_->Update();
}

void StageEditor::UpdateGoalFireworks(float deltaTime) {
    if (mode_ != Mode::GamePlay || gameFlowState_ != GameFlowState::Playing || !goalReached_) return;
    goalFireworkTime_ += deltaTime;
    UpdateGoalEntry();
    struct Cue { float time; float x; float y; Vector4 color; bool burst; bool finale; };
    constexpr Vector4 gold{1.0f, 0.76f, 0.26f, 1.0f};
    constexpr Vector4 cyan{0.30f, 0.95f, 1.0f, 1.0f};
    constexpr Vector4 pink{1.0f, 0.42f, 0.80f, 1.0f};
    constexpr Cue cues[] = {
        {0.06f, -2.1f, 0.0f, gold, false, false},
        {0.17f,  2.1f, 0.0f, cyan, false, false},
        {0.40f, -2.1f, 2.4f, gold, true, false},
        {0.51f,  2.1f, 2.4f, cyan, true, false},
        {0.59f,  0.0f, 0.2f, pink, false, true},
        {1.42f,  0.0f, 3.5f, pink, true, true},
    };
    while (goalFireworkCue_ < static_cast<int>(std::size(cues)) &&
        goalFireworkTime_ >= cues[goalFireworkCue_].time) {
        const Cue& cue = cues[goalFireworkCue_];
        Vector3 origin = goalFireworkOrigin_;
        origin.x += cue.x;
        origin.y += cue.y;
        origin.z += 0.3f;
        if (cue.burst) {
            EmitParticleBurst("goal_firework.obj", origin, cue.color,
                cue.finale ? 34 : 26, cue.finale ? 6.2f : 4.9f, 0.46f, 0.35f, 1.0f);
            if (cue.finale) {
                EmitParticleBurst("goal_firework.obj", origin, gold, 18, 3.4f, 0.38f, 0.45f, 0.86f);
            }
        } else {
            EmitParticleBurst("goal_firework.obj", origin, cue.color,
                4, 0.3f, 0.32f, cue.finale ? 8.6f : 7.3f, 0.48f);
        }
        ++goalFireworkCue_;
    }
    if (goalFireworkTime_ >= 2.35f) {
        const auto currentStage = std::filesystem::path(currentFile_).lexically_normal();
        const auto stage = std::find_if(std::begin(kReleaseStages), std::end(kReleaseStages),
            [&](const ReleaseStageData& entry) {
                return currentStage == std::filesystem::path(entry.path).lexically_normal();
            });
        const bool knownStage = stage != std::end(kReleaseStages);
        if (!stageTwoUnlocked_ && knownStage && stage->unlocksStageTwo) {
            stageTwoUnlocked_ = true;
            stageTwoUnlockTime_ = kStageUnlockDuration;
        }
        const uint64_t elapsed = clearPlayFrames_ * 100 / 60;
        const auto record = RecordCourseTime(knownStage ? stage->recordFile : nullptr, elapsed);
        const auto course = knownStage ? stage->course : Course::Other;
        BeginPrismTransition([this, elapsed, course, record] {
            gameFlowState_ = GameFlowState::Clear;
            clearPresentation_.Start(elapsed, course, record.best, record.improved);
        });
    }
}

void StageEditor::UpdatePlayer(Input* input) {
    constexpr float deltaTime = 1.0f / 60.0f;
    if (respawnEffectActive_) {
        UpdateRespawnEffect(deltaTime);
        return;
    }

    float moveInput = 0.0f;
    float climbInput = 0.0f;
    bool jumpTriggered = false;
    if (input) {
        if (input->PushKey(DIK_A) || input->PushKey(DIK_LEFT)) moveInput -= 1.0f;
        if (input->PushKey(DIK_D) || input->PushKey(DIK_RIGHT)) moveInput += 1.0f;
        const float stickX = input->GetLeftStickX();
        if (std::abs(stickX) > std::abs(moveInput)) moveInput = stickX;
        if (input->PushKey(DIK_W) || input->PushKey(DIK_UP)) climbInput += 1.0f;
        if (input->PushKey(DIK_S) || input->PushKey(DIK_DOWN)) climbInput -= 1.0f;
        const float stickY = input->GetLeftStickY();
        if (std::abs(stickY) > std::abs(climbInput)) climbInput = stickY;
        if (suppressStartJumpUntilReleased_) {
            const bool startInputHeld = input->PushKey(DIK_RETURN) ||
                input->PushKey(DIK_SPACE) ||
                input->PushGamepadButton(XINPUT_GAMEPAD_A);
            // プレイ開始後に全決定ボタンが一度離されるまでは、タイトル画面での
            // 連打をジャンプとして扱わない。離した次の新規入力から通常操作へ戻す。
            if (!startInputHeld) suppressStartJumpUntilReleased_ = false;
            jumpTriggered = false;
        } else {
            jumpTriggered = input->TriggerKey(DIK_RETURN) || input->TriggerKey(DIK_SPACE) ||
                input->TriggerGamepadButton(XINPUT_GAMEPAD_A);
        }
    }

    UpdatePlayerFacingVisual(moveInput, deltaTime);

    if (goalReached_) {
        playerVelocity_ = {};
        if (playerObject_) playerObject_->Update();
        return;
    }

    bool onLadder = false;
    for (size_t i = 0; i < placements_.size(); ++i) {
        if (placements_[i].itemId == 14 && IsPlayerOverlappingPlacement(i, 0.08f)) {
            onLadder = true;
            break;
        }
    }
    airDashReadyFlash_ = (std::max)(0.0f, airDashReadyFlash_ - deltaTime);
    const bool dashTriggered = input && (input->TriggerKey(DIK_LSHIFT) ||
        input->TriggerKey(DIK_RSHIFT) ||
        input->TriggerGamepadButton(XINPUT_GAMEPAD_RIGHT_SHOULDER));
    const bool climbing = onLadder && std::abs(climbInput) > 0.0f;
    if (climbing || playerGrounded_) airDashFrames_ = 0;
    if (dashTriggered && !playerGrounded_ && !onLadder && !airDashUsed_) {
        airDashUsed_ = true;
        airDashFrames_ = playerTuning_.airDashFrames;
        airDashDirection_ = static_cast<float>(playerFacingTarget_);
    }
    const bool dashing = airDashFrames_ > 0;
    const bool wasGrounded = playerGrounded_;
    playerVelocity_.x = dashing ? airDashDirection_ * playerTuning_.airDashSpeed : moveInput * playerTuning_.moveSpeed;
    if (dashing) {
        if (airDashFrames_ % 2 != 0) EmitAirDashTrail();
        --airDashFrames_;
        playerVelocity_.y = 0.0f;
    } else if (climbing) {
        playerVelocity_.y = climbInput * playerTuning_.climbSpeed;
        playerGrounded_ = false;
    } else if (jumpTriggered && playerGrounded_) {
        playerJumpBoostTime_ = 0.21f;
        playerVerticalJump_ = std::abs(moveInput) < 0.15f;
        EmitParticleBurst("jump_streak.obj",
            {playerPosition_.x, playerPosition_.y - kPlayerHalfSize + 0.17f, playerPosition_.z - 0.35f},
            {0.73f, 0.94f, 1.0f, 1.0f}, 5, 0.4f, 0.33f, 1.1f, 0.40f);
        playerVelocity_.y = playerTuning_.jumpSpeed;
        playerGrounded_ = false;
    } else {
        playerVelocity_.y -= playerTuning_.gravity * deltaTime;
    }
    const float motionStartX = playerPosition_.x;
    MovePlayerHorizontal(playerVelocity_.x * deltaTime);
    const float previousPlayerBottom = playerPosition_.y - kPlayerHalfSize;
    playerGrounded_ = false;
    supportingFallingFloor_ = static_cast<size_t>(-1);
    MovePlayerVertical(playerVelocity_.y * deltaTime);
    TryStompEnemy(previousPlayerBottom);
    UpdateGimmickCollisions(input, deltaTime);
    if (goalReached_) {
        return;
    }
    if (respawnEffectActive_) return;
    ResolvePlacedSolidCollisions(previousPlayerBottom);
    if (dashing && (playerVelocity_.x == 0.0f || playerVelocity_.y != 0.0f)) {
        airDashFrames_ = 0;
    }

    if (playerGrounded_) {
        playerVerticalJump_ = false;
        if (!wasGrounded) {
            EmitParticleBurst("landing_dust.obj",
                {playerPosition_.x, playerPosition_.y - kPlayerHalfSize + 0.24f, playerPosition_.z - 0.35f},
                {0.82f, 0.96f, 1.0f, 1.0f}, 6, 1.25f, 0.36f, 0.25f, 0.46f);
        }
        if (airDashUsed_) airDashReadyFlash_ = 0.16f;
        airDashUsed_ = false;
        airDashFrames_ = 0;
        const int tileX = static_cast<int>(std::floor(playerPosition_.x / kTileWorldSize));
        const int tileY = static_cast<int>(std::floor((playerPosition_.y - kPlayerHalfSize - 0.01f) / kTileWorldSize));
        const int tileIndex = TileIndex(tileX, tileY);
        if (GetTileAt(tileX, tileY) == 6 && tileIndex >= 0 &&
            tileIndex < static_cast<int>(runtimeTileActive_.size()) && runtimeTileActive_[tileIndex] != 0) {
            runtimeTileActive_[tileIndex] = 0;
            ShowRuntimeMessage("CRUMBLING!", 0.8f);
        }
    }

    // 落下判定の主条件には、ステージ下端より十分下に置いた固定の復帰ラインを使う。
    // 以前はカメラへの投影結果だけで判定していたため、clip.wが無効になる位置まで
    // 落ちると判定が更新されず、床のない場所で自機が残り続ける場合があった。
    bool fellOutOfStage = playerPosition_.y < kPlayerFallLimitY;

    // 見た目上すでに画面下へ消えた場合は、固定ラインへ到達する前でも復帰させる。
    // こちらは演出を自然にするための補助判定であり、失敗しても上の固定ラインが
    // 最終的に必ず落下を検出する。
    Camera* camera = object3dCommon_ ? object3dCommon_->GetDefaultCamera() : nullptr;
    if (camera) {
        const Vector4 clipPosition = TransformPoint4(
            {playerPosition_.x, playerPosition_.y, playerPosition_.z, 1.0f},
            camera->GetViewProjectionMatrix());
        if (clipPosition.w > 0.001f) {
            const float normalizedDeviceY = clipPosition.y / clipPosition.w;
            fellOutOfStage = fellOutOfStage || normalizedDeviceY < -1.0f;
        }
    }

    // playerRespawnPosition_はPlayer Startを初期値とし、Checkpointまたは
    // Save Pointに触れるたびに直近の位置へ更新される。
    if (fellOutOfStage) {
        BeginRespawnEffect(true);
        return;
    }
    if (playerObject_) {
        UpdatePlayerMotionVisual(playerPosition_.x - motionStartX,
            playerGrounded_ && !wasGrounded, dashing, climbing, deltaTime);
        ApplyPlayerVisualTransform();
    }
}

void StageEditor::ToggleMode(){SetMode(mode_==Mode::Editor?Mode::GamePlay:Mode::Editor);}

// 処理概要: StageEditorが担当する「PlaceItem」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
void StageEditor::PlaceItem(){
    const ItemDefinition* item=FindItem(selectedItemId_); if(!item)return;
    const int gridX = static_cast<int>(std::floor(cursorPosition_.x / kTileWorldSize));
    const int gridY = static_cast<int>(std::floor(cursorPosition_.y / kTileWorldSize));
    if (IsTileItem(selectedItemId_)) {
        PaintTile(gridX, gridY);
        return;
    }
    PushUndo();
    const int existing=FindNearestPlacement(0.25f);
    if(existing>=0){placements_.erase(placements_.begin()+existing);objects_.erase(objects_.begin()+existing);}
    Placement p; p.id=nextPlacementId_++; p.itemId=item->id;
    p.position=cursorPosition_;
    p.rotation=cursorRotation_; p.scale=cursorScale_;
    if(item->id==18)p.variant=selectedDoorId_;
    else if(item->id==4||item->id==5||item->id==19)p.variant=selectedSwitchId_;
    else if(item->id==10)p.variant=selectedTimedGroupId_*10+selectedTimedOrderId_;
    else if(item->id==30)p.variant=selectedConveyorDirection_;
    if(item->id==8)p.moveOffset=movingFloorOffset_;
    placements_.push_back(p); RebuildObjects(); status_="配置しました："+std::string(item->name);
}

// 処理概要: 指定された要素を管理対象から取り除く。
// 注意事項: 削除後に残る参照やインデックスを無効なまま残さない。
void StageEditor::RemoveNearest(){
    const int gridX = static_cast<int>(std::floor(cursorPosition_.x / kTileWorldSize));
    const int gridY = static_cast<int>(std::floor(cursorPosition_.y / kTileWorldSize));
    const int tileIndex = TileIndex(gridX, gridY);
    if (tileIndex >= 0 && tiles_[tileIndex] != 0) {
        PushUndo(); tiles_[tileIndex] = 0; if(tileIndex<static_cast<int>(tileObjects_.size()))tileObjects_[tileIndex].reset(); status_="マスを空にしました"; return;
    }
    // JSONから読み込んだ旧配置に小さな座標ずれが残っていても、同じグリッドセル内なら
    // 削除できるよう半径をセル対角の半分より少し広くする。隣接セルの中心までは届かない。
    const int index=FindNearestPlacement(0.75f); if(index<0){status_="カーソル位置に配置物がありません";return;}
    PushUndo(); placements_.erase(placements_.begin()+index); objects_.erase(objects_.begin()+index); status_="最寄りの配置物を削除しました";
}

// 処理概要: StageEditorが担当する「RotateCursor」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
void StageEditor::RotateCursor(){
    if (IsTileItem(selectedItemId_)) { status_="このタイルは回転不要です"; return; }
    const int index=FindNearestPlacement(0.25f);
    if(index>=0){PushUndo();placements_[index].rotation.y+=kPi*0.5f;if(placements_[index].rotation.y>=kPi*2)placements_[index].rotation.y-=kPi*2;objects_[index]=CreateObject(placements_[index]);status_="配置物を回転しました";return;}
    cursorRotation_.y+=kPi*0.5f;if(cursorRotation_.y>=kPi*2)cursorRotation_.y-=kPi*2;UpdateCursorObject();
}

// 処理概要: 条件に一致するデータまたはリソースを検索する。
// 注意事項: 見つからない場合を正常な結果として扱えるようにする。
int StageEditor::FindNearestPlacement(float maxDistance) const {
    int result=-1; float best=maxDistance*maxDistance;
    for(int i=0;i<static_cast<int>(placements_.size());++i){const float d=DistanceSquared(cursorPosition_,placements_[i].position);if(d<best){best=d;result=i;}}
    return result;
}

const StageEditor::ItemDefinition* StageEditor::FindItem(int id) const {for(const auto& item:kItems)if(item.id==id)return &item;return nullptr;}

std::vector<int> StageEditor::GetVisibleGimmickGuideEntries() const {
    // 図鑑内の並び順。StageEditorの配置IDではなく、ガイド用配列のインデックスを返す。
    std::vector<int> entries;
    for (int entry = 0; entry < static_cast<int>(std::size(kGuideEntries)); ++entry) {
        const int itemId = kGuideEntries[entry].itemId;
        const bool placed = std::any_of(placements_.begin(), placements_.end(),
            [itemId](const Placement& placement) { return placement.itemId == itemId; });
        if (placed) entries.push_back(entry);
    }
    // 編集途中など配置がまだない場合でも、画面を空にせず全項目を確認できるようにする。
    if (entries.empty()) {
        for (int entry = 0; entry < static_cast<int>(std::size(kGuideEntries)); ++entry) {
            entries.push_back(entry);
        }
    }
    return entries;
}

std::vector<int> StageEditor::GetVisibleGimmickGuideCategories() const {
    std::vector<int> categories;
    for (const int entry : GetVisibleGimmickGuideEntries()) {
        const int category = kGuideEntries[entry].category;
        if (std::find(categories.begin(), categories.end(), category) == categories.end()) {
            categories.push_back(category);
        }
    }
    return categories;
}

std::vector<int> StageEditor::GetGimmickGuideEntriesForCategory(int category) const {
    std::vector<int> entries;
    for (const int entry : GetVisibleGimmickGuideEntries()) {
        if (kGuideEntries[entry].category == category) entries.push_back(entry);
    }
    return entries;
}

// 処理概要: 論理配置位置へモデル固有のローカルオフセットを合成する。
// 注意事項: 配置のY回転に追従させ、モデル差し替え時の原点補正をJSONへ混在させない。
Vector3 StageEditor::GetPlacementModelPosition(
    const Placement& placement,
    const Vector3& logicalPosition) const {
    const ItemDefinition* item = FindItem(placement.itemId);
    if (!item) return logicalPosition;
    const float cosine = std::cos(placement.rotation.y);
    const float sine = std::sin(placement.rotation.y);
    return {
        logicalPosition.x + item->modelOffset.x * cosine + item->modelOffset.z * sine,
        logicalPosition.y + item->modelOffset.y,
        logicalPosition.z - item->modelOffset.x * sine + item->modelOffset.z * cosine
    };
}

// 処理概要: 論理回転とモデルの軸補正を合成する。
Vector3 StageEditor::GetPlacementModelRotation(const Placement& placement) const {
    const ItemDefinition* item = FindItem(placement.itemId);
    if (!item) return placement.rotation;
    return {
        placement.rotation.x + item->modelRotation.x,
        placement.rotation.y + item->modelRotation.y,
        placement.rotation.z + item->modelRotation.z
    };
}

// 処理概要: 論理サイズとモデル固有の表示倍率を成分ごとに合成する。
Vector3 StageEditor::GetPlacementModelScale(const Placement& placement) const {
    const ItemDefinition* item = FindItem(placement.itemId);
    if (!item) return placement.scale;
    return {
        placement.scale.x * item->modelScale.x,
        placement.scale.y * item->modelScale.y,
        placement.scale.z * item->modelScale.z
    };
}

// 処理概要: 描画モデルに依存しない論理当たり判定の半径を返す。
Vector3 StageEditor::GetPlacementHalfExtents(const Placement& placement) const {
    const ItemDefinition* item = FindItem(placement.itemId);
    const Vector3 colliderScale = item ? item->colliderScale : Vector3{1.0f, 1.0f, 1.0f};
    return {
        (std::max)(std::abs(placement.scale.x * colliderScale.x) * 0.5f, 0.15f),
        (std::max)(std::abs(placement.scale.y * colliderScale.y) * 0.5f, 0.15f),
        (std::max)(std::abs(placement.scale.z * colliderScale.z) * 0.5f, 0.15f)
    };
}

// 処理概要: 論理Transformを保持したまま、描画側へモデル補正を適用する。
void StageEditor::ApplyPlacementVisualTransform(
    Object3d* object,
    const Placement& placement,
    const Vector3& logicalPosition) const {
    if (!object) return;
    object->SetPosition(GetPlacementModelPosition(placement, logicalPosition));
    object->SetRotation(GetPlacementModelRotation(placement));
    object->SetScale(GetPlacementModelScale(placement));
}

// 処理概要: 担当機能で使用するオブジェクトまたはGPUリソースを生成する。
// 注意事項: 生成条件、所有者、破棄タイミングを明確にする。
std::unique_ptr<Object3d> StageEditor::CreateObject(const Placement& p) const {
    const ItemDefinition* item = FindItem(p.itemId);
    if (!item || !stageObjectFactory_) return nullptr;

    StageObjectCreateInfo createInfo{};
    createInfo.modelDirectory = item->modelDirectory;
    createInfo.modelFile = item->modelFile;
    createInfo.position = GetPlacementModelPosition(p, p.position);
    createInfo.rotation = GetPlacementModelRotation(p);
    createInfo.scale = GetPlacementModelScale(p);
    createInfo.color = item->color;
    return stageObjectFactory_->Create(createInfo);
}

// 処理概要: StageEditorが担当する「RebuildObjects」処理を実行する。
// 注意事項: 呼び出し順序と所有データの整合性を保ちながら状態を更新する。
void StageEditor::RebuildObjects(){
    objects_.clear();
    objects_.reserve(placements_.size());
    for(const auto& p:placements_)objects_.push_back(CreateObject(p));
    tileObjects_.clear();
    tileObjects_.resize(tiles_.size());
    for (int y = 0; y < stageHeight_; ++y) {
        for (int x = 0; x < stageWidth_; ++x) {
            const int itemId = GetTileAt(x, y);
            if (itemId == 0) continue;
            Placement tile;
            tile.itemId = itemId;
            tile.position = GridToWorld(x, y);
            tile.scale = {1.0f, 1.0f, 1.0f};
            tileObjects_[y * stageWidth_ + x] = CreateObject(tile);
        }
    }
}

// 処理概要: フレーム入力と経過時間を反映し、担当する状態を更新する。
// 注意事項: 描画前に呼び出し、前フレームの状態との順序を保つ。
void StageEditor::UpdateCursorObject(){
    const ItemDefinition* item=FindItem(selectedItemId_); if(!item||!object3dCommon_)return;
    Placement p; p.itemId=selectedItemId_;p.position=cursorPosition_;p.rotation=cursorRotation_;p.scale=cursorScale_;
    cursorObject_=CreateObject(p); if(cursorObject_){Vector4 c=item->color;c.w=.42f;cursorObject_->SetColor(c);cursorObject_->SetEnableLighting(false);}
}

StageEditor::Snapshot StageEditor::MakeSnapshot()const{return{tiles_,placements_,nextPlacementId_};}
void StageEditor::PushUndo(){undoStack_.push_back(MakeSnapshot());if(undoStack_.size()>100)undoStack_.erase(undoStack_.begin());redoStack_.clear();}
void StageEditor::Undo(){if(undoStack_.empty())return;redoStack_.push_back(MakeSnapshot());auto s=undoStack_.back();undoStack_.pop_back();tiles_=std::move(s.tiles);placements_=std::move(s.placements);nextPlacementId_=s.nextId;RebuildObjects();status_="元に戻す";}
void StageEditor::Redo(){if(redoStack_.empty())return;undoStack_.push_back(MakeSnapshot());auto s=redoStack_.back();redoStack_.pop_back();tiles_=std::move(s.tiles);placements_=std::move(s.placements);nextPlacementId_=s.nextId;RebuildObjects();status_="やり直す";}

void StageEditor::NewStage(){placements_.clear();tiles_.assign(stageWidth_*stageHeight_,0);tileObjects_.clear();tileObjects_.resize(tiles_.size());objects_.clear();nextPlacementId_=1;undoStack_.clear();redoStack_.clear();currentFile_.clear();stageName_="new_stage";cursorPosition_=GridToWorld(0,2);cursorRotation_={};const auto* item=FindItem(selectedItemId_);cursorScale_=(item&&!IsTileItem(item->id))?item->defaultScale:Vector3{1,1,1};UpdateCursorObject();ResetPlayer();status_="空のステージを作成しました。名前を入力して保存してください。";}

// 処理概要: 更新済みの状態を使用して、担当する表示またはデバッグUIを描画する。
// 注意事項: GPUリソースと描画パイプラインが初期化済みであることを前提とする。
void StageEditor::DrawFilePanel(){
#ifdef USE_IMGUI
    if(!ImGui::CollapsingHeader("ステージファイル",ImGuiTreeNodeFlags_DefaultOpen))return;
    int dimensions[2]={stageWidth_,stageHeight_};
    if(ImGui::InputInt2("サイズ（マス）",dimensions)){
        const int newWidth=std::clamp(dimensions[0],1,2000);
        const int newHeight=std::clamp(dimensions[1],kMinStageHeight,200);
        if(newWidth!=stageWidth_||newHeight!=stageHeight_){
            std::vector<int> resized(newWidth*newHeight,0);
            for(int y=0;y<(std::min)(stageHeight_,newHeight);++y)
                for(int x=0;x<(std::min)(stageWidth_,newWidth);++x)
                    resized[y*newWidth+x]=tiles_[y*stageWidth_+x];
            tiles_=std::move(resized);stageWidth_=newWidth;stageHeight_=newHeight;stageDepth_=1;RebuildObjects();
        }
    }
    ImGui::TextDisabled("1マス＝16 × 16ピクセル／%.1fワールド単位",kTileWorldSize);
    if(ImGui::Button("空のステージを作成",{-1,28}))NewStage();
    char name[96]{};std::copy_n(stageName_.c_str(),(std::min)(stageName_.size(),sizeof(name)-1),name);
    if(ImGui::InputText("表示名",name,sizeof(name)))stageName_=name;
    ImGui::TextDisabled("ファイル名：%s.json",SanitizeFileName(stageName_).c_str());
    if(ImGui::Button("新しいファイルに保存",{-1,34}))SaveAsNewStage();

    // currentFile_には、最後にロードまたは保存したステージのファイルパスが入る。
    // 新規ステージ作成直後など、対象ファイルがまだ決まっていない状態では
    // 間違ったファイルを上書きしないようにボタンを操作不能にする。
    if(currentFile_.empty()){
        ImGui::BeginDisabled();
        ImGui::Button("読み込み中のファイルに上書き",{-1,34});
        ImGui::EndDisabled();
        ImGui::TextDisabled("上書きするには先に読み込みか保存をしてください。");
    }else{
        // 実際に上書きされるファイル名を表示し、ユーザーが保存先を確認できるようにする。
        const std::string loadedFileName=std::filesystem::path(currentFile_).filename().string();
        ImGui::TextDisabled("読み込み中：%s",loadedFileName.c_str());

        // ボタンを押しただけでは上書きせず、確認用のモーダルを開く。
        // これにより、操作ミスによるステージデータの消失を防ぐ。
        if(ImGui::Button("読み込み中のファイルに上書き",{-1,34})){
            ImGui::OpenPopup("ステージ上書きの確認");
        }
    }

    // 上書きは元の内容を置き換える操作なので、実行前に必ず確認を取る。
    if(ImGui::BeginPopupModal("ステージ上書きの確認",nullptr,ImGuiWindowFlags_AlwaysAutoResize)){
        ImGui::TextUnformatted("現在の編集内容でこのファイルを上書きしますか？");

        // ポップアップを表示している間に保存対象が失われた場合も考慮し、
        // currentFile_が空なら安全な代替文字列を表示する。
        const std::string overwriteFileName=currentFile_.empty()
            ? "(no file)"
            : std::filesystem::path(currentFile_).filename().string();
        ImGui::Text("%s",overwriteFileName.c_str());
        ImGui::Spacing();

        if(ImGui::Button("上書き",{150,32})){
            // 確認後にだけ、現在ロードしているファイルへ保存する。
            SaveCurrentStage();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if(ImGui::Button("キャンセル",{100,32})){
            // キャンセル時はファイルへ一切書き込まず、確認画面だけを閉じる。
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if(ImGui::Button("一覧を更新"))RefreshStageFiles();
    std::string preview=selectedStageFile_>=0&&selectedStageFile_<static_cast<int>(stageFiles_.size())?std::filesystem::path(stageFiles_[selectedStageFile_]).filename().string():"ステージを選択…";
    if(ImGui::BeginCombo("読み込み",preview.c_str())){for(int i=0;i<static_cast<int>(stageFiles_.size());++i){std::string f=std::filesystem::path(stageFiles_[i]).filename().string();if(ImGui::Selectable(f.c_str(),selectedStageFile_==i))selectedStageFile_=i;}ImGui::EndCombo();}
    if(selectedStageFile_>=0&&selectedStageFile_<static_cast<int>(stageFiles_.size())&&ImGui::Button("選択したステージを読み込む",{-1,28}))LoadStage(stageFiles_[selectedStageFile_]);

    const bool hasSelectedStage =
        selectedStageFile_ >= 0 && selectedStageFile_ < static_cast<int>(stageFiles_.size());
    if(!hasSelectedStage) ImGui::BeginDisabled();
    if(ImGui::Button("選択したステージを削除",{-1,28})){
        // 一覧の選択が後から変わっても別ファイルを消さないよう、
        // 確認画面を開く時点で削除対象のパスを固定する。
        pendingDeleteFile_=stageFiles_[selectedStageFile_];
        ImGui::OpenPopup("ステージ削除の確認");
    }
    if(!hasSelectedStage) ImGui::EndDisabled();

    // ステージ削除は元に戻せないため、ファイル名を表示して必ず確認を取る。
    if(ImGui::BeginPopupModal("ステージ削除の確認",nullptr,ImGuiWindowFlags_AlwaysAutoResize)){
        ImGui::TextUnformatted("このステージファイルを完全に削除しますか？");
        const std::string deleteFileName=pendingDeleteFile_.empty()
            ? "(no file)"
            : std::filesystem::path(pendingDeleteFile_).filename().string();
        ImGui::TextColored({1.0f,0.35f,0.25f,1.0f},"%s",deleteFileName.c_str());
        ImGui::Spacing();

        if(ImGui::Button("削除",{150,32})){
            DeleteStageFile(pendingDeleteFile_);
            pendingDeleteFile_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if(ImGui::Button("キャンセル",{100,32})){
            pendingDeleteFile_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
#endif
}

// 処理概要: 導入カメラ演出の進行度を0～1で返す。
float StageEditor::GetIntroCameraProgress() const {
    return std::clamp(introCameraTimer_ / kIntroCameraDuration,0.0f,1.0f);
}

// 処理概要: 導入カメラが最初に映すスタート位置を返す。
float StageEditor::GetIntroCameraStartX() const {
    return playerRespawnPosition_.x;
}

// 処理概要: 導入カメラの目的地となるゴール位置を返す。
float StageEditor::GetIntroCameraGoalX() const {
    for (const Placement& placement : placements_) {
        if (placement.itemId == 17) return placement.position.x;
    }
    // ゴール未配置のテストステージでは右端を目的地として演出を成立させる。
    return static_cast<float>(stageWidth_)*kTileWorldSize;
}

// 処理概要: 更新済みの状態を使用して、担当する表示またはデバッグUIを描画する。
// 注意事項: GPUリソースと描画パイプラインが初期化済みであることを前提とする。
void StageEditor::DrawPlaylistManager(){
#ifdef USE_IMGUI
    if(!ImGui::CollapsingHeader("プレイ順の管理",ImGuiTreeNodeFlags_DefaultOpen))return;
    ImGui::TextDisabled("Resources/Stages/sequence.txt");
    ImGui::TextUnformatted("追加できるステージ");
    ImGui::BeginChild("AvailableStages",{0,110},true);
    for(int i=0;i<static_cast<int>(availableFiles_.size());++i)if(ImGui::Selectable(availableFiles_[i].c_str(),selectedAvailableIndex_==i))selectedAvailableIndex_=i;
    ImGui::EndChild();
    if(ImGui::Button("プレイ順に追加",{-1,28})&&selectedAvailableIndex_>=0&&selectedAvailableIndex_<static_cast<int>(availableFiles_.size())){campaignFiles_.push_back(availableFiles_[selectedAvailableIndex_]);availableFiles_.erase(availableFiles_.begin()+selectedAvailableIndex_);selectedAvailableIndex_=-1;}
    ImGui::Spacing();
    ImGui::TextUnformatted("登録済みのプレイ順");
    ImGui::BeginChild("CampaignStages",{0,140},true);
    for(int i=0;i<static_cast<int>(campaignFiles_.size());++i){std::string label="ステージ "+std::to_string(i+1)+": "+campaignFiles_[i];if(ImGui::Selectable(label.c_str(),selectedCampaignIndex_==i))selectedCampaignIndex_=i;}
    ImGui::EndChild();
    if(ImGui::Button("一覧から外す")&&selectedCampaignIndex_>=0&&selectedCampaignIndex_<static_cast<int>(campaignFiles_.size())){availableFiles_.push_back(campaignFiles_[selectedCampaignIndex_]);campaignFiles_.erase(campaignFiles_.begin()+selectedCampaignIndex_);selectedCampaignIndex_=-1;}
    ImGui::SameLine();if(ImGui::Button("上へ")&&selectedCampaignIndex_>0){std::swap(campaignFiles_[selectedCampaignIndex_],campaignFiles_[selectedCampaignIndex_-1]);--selectedCampaignIndex_;}
    ImGui::SameLine();if(ImGui::Button("下へ")&&selectedCampaignIndex_>=0&&selectedCampaignIndex_+1<static_cast<int>(campaignFiles_.size())){std::swap(campaignFiles_[selectedCampaignIndex_],campaignFiles_[selectedCampaignIndex_+1]);++selectedCampaignIndex_;}
    ImGui::Separator();if(ImGui::Button("プレイ順を保存"))SavePlaylist();ImGui::SameLine();if(ImGui::Button("再読み込み"))LoadPlaylist();
#endif
}

std::string StageEditor::SanitizeFileName(const std::string& value){std::string r;for(unsigned char c:value)if(c>=0x80||std::isalnum(c)||c=='_'||c=='-'||c==' ')r.push_back(static_cast<char>(c));return r.empty()?"stage":r;}
std::string StageEditor::MakeUniqueStagePath()const{namespace fs=std::filesystem;const fs::path dir="Resources/Stages";const std::string base=SanitizeFileName(stageName_);fs::path p=dir/(base+".json");for(int n=2;fs::exists(p);++n)p=dir/(base+"_"+std::to_string(n)+".json");return p.generic_string();}

// 処理概要: 現在の状態を再読込可能な形式で永続化する。
// 注意事項: 保存先と書き込み結果を検証し、失敗を呼び出し側へ伝える。
bool StageEditor::SaveAsNewStage(){
#ifdef USE_IMGUI
    // 新規保存では、既存ファイルと名前が重ならないパスを作成する。
    // JSONの生成と書き込み自体は、上書き保存と同じ共通関数へ任せる。
    return SaveStageToPath(MakeUniqueStagePath(),"新規保存しました：");
#else
    return false;
#endif
}

// 処理概要: 現在の状態を再読込可能な形式で永続化する。
// 注意事項: 保存先と書き込み結果を検証し、失敗を呼び出し側へ伝える。
bool StageEditor::SaveCurrentStage(){
#ifdef USE_IMGUI
    // ロード済みのファイルがない場合、上書き先を判断できないため保存しない。
    // UI側でもボタンを無効化しているが、関数側でも検査することで安全性を高める。
    if(currentFile_.empty()){
        status_="上書きできません：ステージが読み込まれていません";
        return false;
    }

    const std::filesystem::path currentPath=currentFile_;

    // ステージデータ以外のファイルを誤って上書きしないよう、
    // 拡張子が.jsonであり、実際に存在するファイルであることを確認する。
    if(currentPath.extension()!=".json"||!std::filesystem::is_regular_file(currentPath)){
        status_="上書きできません：元のファイルが見つかりません";
        return false;
    }

    // LoadStage()で記録したcurrentFile_をそのまま保存先として使用する。
    // これにより「ロード → 編集 → 同じファイルへ保存」という流れになる。
    return SaveStageToPath(currentPath.generic_string(),"上書き保存しました：");
#else
    return false;
#endif
}

// 処理概要: 現在の状態を再読込可能な形式で永続化する。
// 注意事項: 保存先と書き込み結果を検証し、失敗を呼び出し側へ伝える。
bool StageEditor::SaveStageToPath(const std::string& path,const std::string& successMessage){
#ifdef USE_IMGUI
    namespace fs=std::filesystem;

    // Resources/Stagesフォルダーが存在しない場合でも保存できるよう、
    // 書き込み前に保存先の親フォルダーを作成する。
    std::error_code directoryError;
    fs::create_directories(fs::path(path).parent_path(),directoryError);
    if(directoryError){
        status_="保存できません：ステージフォルダーを作成できませんでした";
        return false;
    }

    // ここから先は、新規保存と上書き保存で共通となるJSON生成処理。
    // ステージの基本設定、タイル、配置オブジェクトを1つのJSONへまとめる。
    nlohmann::json root;root["version"]=6;root["name"]=stageName_;root["coordinate_system"]="tilemap_xy";root["tile_size"]=kTileSizePixels;root["tile_world_size"]=kTileWorldSize;root["size"]={stageWidth_,stageHeight_};
    root["placement_transform"]="logical";
    root["model_corrections"]="item_definition";

    // タイルは二次元配列として保存する。
    // y行ごとにx方向のタイルIDを並べることで、ロード時に同じ配置を復元できる。
    root["tiles"]=nlohmann::json::array();
    for(int y=0;y<stageHeight_;++y){nlohmann::json row=nlohmann::json::array();for(int x=0;x<stageWidth_;++x)row.push_back(GetTileAt(x,y));root["tiles"].push_back(std::move(row));}

    // 敵やギミックなどの配置物は、固有IDとTransform、種類別の追加情報を保存する。
    // variantにはコンベアの向きなど、move_offsetには移動床の移動量などが入る。
    root["objects"]=nlohmann::json::array();
    for(const auto& p:placements_)root["objects"].push_back({{"id",p.id},{"item_id",p.itemId},{"position",{p.position.x,p.position.y,p.position.z}},{"rotation",{p.rotation.x,p.rotation.y,p.rotation.z}},{"scale",{p.scale.x,p.scale.y,p.scale.z}},{"variant",p.variant},{"move_offset",{p.moveOffset.x,p.moveOffset.y,p.moveOffset.z}}});

    // std::ios::truncを指定すると、既存ファイルの場合は古い内容を消してから書き直す。
    // 新規ファイルの場合は、通常どおり新しいファイルが作成される。
    std::ofstream out(path,std::ios::trunc);
    if(!out){
        status_="保存先を開けませんでした："+path;
        return false;
    }

    // setw(2)でインデント付きJSONとして保存し、手作業でも内容を確認しやすくする。
    out<<std::setw(2)<<root;
    out.flush();

    // ディスク容量不足などで書き込み途中に失敗した場合を検知する。
    if(!out){
        status_="書き込みに失敗しました："+path;
        return false;
    }

    // 保存成功後は、このファイルを次回の上書き対象として記録する。
    // 新規保存した直後でも、続けて同じファイルへ上書きできるようになる。
    currentFile_=path;
    status_=successMessage+path;

    // ファイル一覧とプレイリスト候補を更新し、保存した内容をUIへ即時反映する。
    RefreshStageFiles();
    LoadPlaylist();
    return true;
#else
    return false;
#endif
}

// 処理概要: 外部データを読み込み、実行時に扱える形式へ変換する。
// 注意事項: 読込失敗時に既存の有効な状態を不必要に破壊しない。
bool StageEditor::LoadStage(const std::string& path){
    try{std::ifstream in(path);if(!in)throw std::runtime_error("file not found");nlohmann::json root;in>>root;std::vector<Placement> loaded;uint32_t maxId=0;
        // 旧ファイルの座標原点と行順を維持し、足りないマスだけ上へ追加する。
        auto size=root.value("size",std::vector<int>{200,kMinStageHeight});if(size.size()>=2){stageWidth_=std::clamp(size[0],1,2000);stageHeight_=std::clamp(size[1],kMinStageHeight,200);stageDepth_=1;}
        tiles_.assign(stageWidth_*stageHeight_,0);
        if(root.contains("tiles")&&root["tiles"].is_array()){
            const auto& rows=root["tiles"];
            for(int y=0;y<(std::min)(stageHeight_,static_cast<int>(rows.size()));++y){if(!rows[y].is_array())continue;for(int x=0;x<(std::min)(stageWidth_,static_cast<int>(rows[y].size()));++x){const int itemId=rows[y][x].get<int>();if(IsTileItem(itemId))tiles_[y*stageWidth_+x]=itemId;}}
        }
        const auto objectJson=root.contains("objects")?root["objects"]:root.value("placements",nlohmann::json::array());
        for(const auto& j:objectJson){Placement p;p.id=j.value("id",0u);p.itemId=j.value("item_id",0);p.variant=j.value("variant",0);auto pos=j.value("position",std::vector<float>{0,0,0});auto rot=j.value("rotation",std::vector<float>{0,0,0});auto scale=j.value("scale",std::vector<float>{1,1,1});auto move=j.value("move_offset",std::vector<float>{0,3,0});if(pos.size()!=3||rot.size()!=3||scale.size()!=3||move.size()!=3)continue;p.position={pos[0],pos[1],pos[2]};p.rotation={rot[0],rot[1],rot[2]};p.scale={scale[0],scale[1],scale[2]};p.moveOffset={move[0],move[1],move[2]};
            // 旧チェックポイントは座標と配置IDを維持し、セーブ旗へ移行する。
            if (p.itemId == 26) {
                p.itemId = 31;
                p.scale = FindItem(31)->defaultScale;
                p.rotation = {};
            }
            if (!FindItem(p.itemId)) continue;
            if(!root.contains("tiles")&&IsTileItem(p.itemId)){const int x=std::clamp(static_cast<int>(std::floor(p.position.x/kTileWorldSize)),0,stageWidth_-1);const int y=std::clamp(static_cast<int>(std::floor(p.position.y/kTileWorldSize)),0,stageHeight_-1);tiles_[y*stageWidth_+x]=p.itemId;}
            else{loaded.push_back(p);maxId=(std::max)(maxId,p.id);}}
        placements_=std::move(loaded);nextPlacementId_=maxId+1;currentFile_=path;stageName_=root.value("name",std::filesystem::path(path).stem().string());undoStack_.clear();redoStack_.clear();RebuildObjects();ResetPlayer();status_="読み込みました："+path;return true;
    }catch(const std::exception& e){status_=std::string("読み込みに失敗しました：")+e.what();return false;}
}

// 処理概要: Resources/Stages内にある指定ステージJSONを削除する。
// 注意事項: ディレクトリ外やJSON以外のファイルは削除対象にしない。
bool StageEditor::DeleteStageFile(const std::string& path){
#ifdef USE_IMGUI
    namespace fs=std::filesystem;
    std::error_code error;

    // 相対パス表記や「..」によるディレクトリ移動を正規化し、
    // Resources/Stages直下のJSONだけが削除できることを確認する。
    const fs::path stageDirectory=fs::weakly_canonical("Resources/Stages",error);
    if(error){
        status_="削除できません：ステージフォルダーが見つかりません";
        return false;
    }
    const fs::path target=fs::weakly_canonical(path,error);
    if(error||target.parent_path()!=stageDirectory||target.extension()!=".json"){
        status_="削除できません：ステージファイルが無効です";
        return false;
    }
    if(!fs::is_regular_file(target,error)||error){
        status_="削除できません：ステージファイルが見つかりません";
        return false;
    }

    const std::string deletedName=target.filename().string();
    if(!fs::remove(target,error)||error){
        status_="削除できませんでした："+deletedName;
        return false;
    }

    // 削除したステージがプレイリストに残るとRelease実行時のロードに失敗するため、
    // 同じファイル名をすべて取り除き、sequence.txtも同時に更新する。
    campaignFiles_.erase(
        std::remove(campaignFiles_.begin(),campaignFiles_.end(),deletedName),
        campaignFiles_.end());
    SavePlaylist();

    // 現在ロード中のファイルを削除した場合、メモリ上の編集内容は残すが、
    // 存在しないファイルへの上書き保存はできないよう対象パスを解除する。
    std::error_code currentError;
    if(!currentFile_.empty()&&fs::weakly_canonical(currentFile_,currentError)==target&&!currentError){
        currentFile_.clear();
    }

    RefreshStageFiles();
    LoadPlaylist();
    status_="削除しました："+deletedName;
    return true;
#else
    (void)path;
    return false;
#endif
}

void StageEditor::RefreshStageFiles(){stageFiles_.clear();selectedStageFile_=-1;std::error_code ec;const std::filesystem::path dir="Resources/Stages";if(!std::filesystem::exists(dir,ec))return;for(const auto& e:std::filesystem::directory_iterator(dir,ec))if(e.is_regular_file()&&e.path().extension()==".json")stageFiles_.push_back(e.path().generic_string());std::sort(stageFiles_.begin(),stageFiles_.end());}

// 処理概要: 外部データを読み込み、実行時に扱える形式へ変換する。
// 注意事項: 読込失敗時に既存の有効な状態を不必要に破壊しない。
void StageEditor::LoadPlaylist(){
    campaignFiles_.clear();availableFiles_.clear();std::ifstream in("Resources/Stages/sequence.txt");std::string line;while(std::getline(in,line))if(!line.empty())campaignFiles_.push_back(line);
    for(const auto& path:stageFiles_){const std::string name=std::filesystem::path(path).filename().string();if(std::find(campaignFiles_.begin(),campaignFiles_.end(),name)==campaignFiles_.end())availableFiles_.push_back(name);}
    selectedCampaignIndex_=selectedAvailableIndex_=-1;
}
void StageEditor::SavePlaylist(){std::filesystem::create_directories("Resources/Stages");std::ofstream out("Resources/Stages/sequence.txt");for(const auto& file:campaignFiles_)out<<file<<'\n';status_="プレイ順を保存しました";}
