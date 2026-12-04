#include "ClearPresentationController.h"

#include "Camera.h"
#include "ModelManager.h"
#include "Object3dCommon.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

#ifdef USE_IMGUI
#include "externals/imgui/imgui.h"
#endif

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr int kCourseLetters = 6;
constexpr int kClearLetterCount = kCourseLetters + 5;
constexpr float kLetterStart = 0.56f;
constexpr float kLetterDelay = 0.085f;
constexpr float kLetterDuration = 0.62f;
constexpr size_t kLastLetterOrder = 3;
constexpr float kHeadlineLockTime = kLetterStart + kLetterDelay * kLastLetterOrder + kLetterDuration;
constexpr size_t kOpeningSalvoCount = 64;
constexpr size_t kEncoreSalvoCount = 56;
constexpr size_t kConfettiShowerCount = 68;
constexpr size_t kCelebrationPieceCount =
    kOpeningSalvoCount + kEncoreSalvoCount + kConfettiShowerCount;
constexpr float kShowerDelay = 1.02f;
constexpr float kShowerStagger = 0.035f;
constexpr float kShowerLife = 1.80f;
constexpr float kStampStart = kHeadlineLockTime + kShowerDelay + 22.0f * kShowerStagger +
    kShowerLife + 0.50f + 0.06f;
}

void ClearPresentationController::Initialize(
    Object3dCommon* common, uint32_t environmentTexture) {
    common_ = common;
    environmentTexture_ = environmentTexture;

    prompt_ = CreateLayeredText("press_enter_stage_select.obj");
    diorama_[LeftFloor] = CreateObject("Resources/Block/PrismRuin", "prism_ruin_ground.obj");
    diorama_[RightFloor] = CreateObject("Resources/Block/PrismRuin", "prism_ruin_ground.obj");
    diorama_[Runner] = CreateObject("Resources/Player", "prism_runner_idle.obj");
    diorama_[GoalFrame] = CreateObject("Resources/Goal/PrismBeacon", "prism_beacon_frame.obj");
    diorama_[GoalDoor] = CreateObject("Resources/Goal/PrismBeacon", "prism_beacon_door.obj");
    diorama_[FallingFloor] = CreateObject("Resources/Block/FallingRuin", "falling_ruin_idle.obj");
    diorama_[SpringPad] = CreateObject("Resources/Gimmick/PrismSpringPad", "prism_spring_pad_idle.obj");
    diorama_[Key] = CreateObject("Resources/Gimmick/PrismKey", "prism_key.obj");
    diorama_[LockedDoor] = CreateObject("Resources/Gimmick/PrismLockedDoor", "prism_locked_door.obj");
    constexpr const char* poses[]{"prism_runner_idle.obj", "prism_runner_jump_vertical_boost.obj",
        "prism_runner_jump_vertical_mid.obj", "prism_runner_land.obj"};
    for (size_t i = 0; i < runnerPoses_.size(); ++i)
        runnerPoses_[i] = ModelManager::Load("Resources/Player", poses[i]);
    for (auto& glint : goalGlints_)
        glint = CreateObject("Resources/Particles/Action", "title_glint.obj");
    timeLabel_ = CreateLayeredText("clear_time_label.obj");
    bestTimeLabel_ = CreateLayeredText("best_time_label.obj");
    recordLabel_ = CreateLayeredText("new_record_label.obj");
    for (size_t i = 0; i < 10; ++i) {
        char fileName[32]{};
        std::snprintf(fileName, sizeof(fileName), "clear_time_%zu.obj", i);
        timeModels_[i] = ModelManager::Load("Resources/Clear", fileName);
    }
    timeModels_[10] = ModelManager::Load("Resources/Clear", "clear_time_colon.obj");
    timeModels_[11] = ModelManager::Load("Resources/Clear", "clear_time_dot.obj");
    for (auto& character : timeCharacters_) character = CreateLayeredText("clear_time_0.obj");
    for (auto& character : bestTimeCharacters_) character = CreateLayeredText("clear_time_0.obj");
    letterObjects_.reserve(kClearLetterCount);
    for (int i = 0; i < kClearLetterCount; ++i) {
        char fileName[64]{};
        std::snprintf(fileName, sizeof(fileName), "goal_clear_letter_%02d.obj", i);
        letterObjects_.push_back(CreateLayeredText(fileName));
    }

    Model* blockModel = ModelManager::Load("Resources/Particles/Action", "clear_confetti.obj");
    constexpr Vector3 offsets[] = {
        {-7.5f, 3.7f, 25.0f}, {-6.2f, -3.0f, 27.0f}, {-4.6f, 2.3f, 28.5f},
        {-3.0f, -4.0f, 25.8f}, {-1.5f, 3.8f, 27.8f}, {-0.3f, -3.4f, 29.0f},
        {1.4f, 3.2f, 26.2f}, {2.9f, -3.8f, 28.2f}, {4.5f, 2.6f, 27.3f},
        {5.8f, -2.7f, 25.5f}, {7.1f, 3.5f, 28.6f}, {8.0f, -0.7f, 26.6f}
    };
    constexpr Vector4 colors[] = {
        {0.12f, 0.88f, 1.00f, 0.58f},
        {1.00f, 0.82f, 0.24f, 0.62f},
        {0.92f, 0.98f, 1.00f, 0.52f}
    };
    ambientBlocks_.reserve(std::size(offsets));
    for (size_t i = 0; i < std::size(offsets); ++i) {
        AmbientBlock block{};
        block.object = std::make_unique<Object3d>();
        block.object->Initialize(common_);
        block.object->SetModel(blockModel);
        block.object->SetEnableLighting(false);
        block.object->SetEnvironmentTexture(environmentTexture_);
        block.object->SetEnvironmentCoefficient(0.0f);
        block.baseOffset = offsets[i];
        block.color = colors[i % std::size(colors)];
        block.phase = static_cast<float>(i) * 0.81f;
        block.speed = 0.42f + static_cast<float>(i % 4) * 0.08f;
        block.scale = 0.20f + static_cast<float>(i % 3) * 0.055f;
        ambientBlocks_.push_back(std::move(block));
    }
    celebrationConfetti_.reserve(kCelebrationPieceCount);
    for (size_t i = 0; i < kCelebrationPieceCount; ++i) {
        auto object = std::make_unique<Object3d>();
        object->Initialize(common_);
        object->SetModel(blockModel);
        object->SetEnableLighting(false);
        object->SetEnvironmentTexture(environmentTexture_);
        object->SetEnvironmentCoefficient(0.0f);
        celebrationConfetti_.push_back({std::move(object), false});
    }
    Reset();
}

void ClearPresentationController::Finalize() {
    Reset();
    ambientBlocks_.clear();
    celebrationConfetti_.clear();
    letterObjects_.clear();
    prompt_ = {};
    diorama_ = {};
    goalGlints_ = {};
    runnerPoses_ = {};
    timeLabel_ = {};
    bestTimeLabel_ = {};
    recordLabel_ = {};
    timeCharacters_ = {};
    bestTimeCharacters_ = {};
    timeModels_.fill(nullptr);
    common_ = nullptr;
    environmentTexture_ = 0;
}

void ClearPresentationController::SetTimeGlyphs(uint64_t elapsedCentiseconds,
    std::array<unsigned, 8>& glyphs, std::array<ClearLetter, 8>& characters) {
    // Fixed-width MM:SS.cc, saturating instead of wrapping if a run exceeds 99 minutes.
    const auto time = (std::min)(elapsedCentiseconds, uint64_t{599999});
    const auto minutes = static_cast<unsigned>(time / 6000);
    const auto seconds = static_cast<unsigned>((time / 100) % 60);
    const auto centiseconds = static_cast<unsigned>(time % 100);
    glyphs = {minutes / 10, minutes % 10, 10, seconds / 10,
        seconds % 10, 11, centiseconds / 10, centiseconds % 10};
    for (size_t i = 0; i < characters.size(); ++i) {
        auto& character = characters[i];
        Model* model = timeModels_[glyphs[i]];
        character.face->SetModel(model);
        character.backing->SetModel(model);
        for (auto& segment : character.outline) segment->SetModel(model);
        character.visible = false;
    }
}

void ClearPresentationController::Start(uint64_t elapsedCentiseconds, Course course,
    const std::optional<uint64_t>& bestCentiseconds, bool newRecord) {
    Reset();
    course_ = course;
    showBestTime_ = bestCentiseconds.has_value();
    newRecord_ = showBestTime_ && newRecord;
    SetTimeGlyphs(elapsedCentiseconds, timeGlyphs_, timeCharacters_);
    if (bestCentiseconds) SetTimeGlyphs(*bestCentiseconds, bestTimeGlyphs_, bestTimeCharacters_);
    active_ = true;
}

void ClearPresentationController::Reset() {
    active_ = false;
    exitActive_ = false;
    presentationTimer_ = 0.0f;
    ambientTimer_ = 0.0f;
    exitTimer_ = 0.0f;
    prompt_.visible = false;
    dioramaVisible_ = false;
    goalGlintsVisible_ = false;
    timeLabel_.visible = false;
    bestTimeLabel_.visible = false;
    recordLabel_.visible = false;
    showBestTime_ = false;
    newRecord_ = false;
    for (auto& character : timeCharacters_) character.visible = false;
    for (auto& character : bestTimeCharacters_) character.visible = false;
}

void ClearPresentationController::Update(
    float deltaTime, const Camera* camera, bool enterTriggered) {
    if (!active_ || !camera) return;

    presentationTimer_ += deltaTime;
    ambientTimer_ += deltaTime;
    if (!exitActive_ && presentationTimer_ >= kInputDelay && enterTriggered) {
        exitActive_ = true;
        exitTimer_ = 0.0f;
    }
    if (exitActive_) exitTimer_ += deltaTime;

    const Vector3& cameraPosition = camera->GetTranslate();
    const float exitProgress = exitActive_
        ? std::clamp(exitTimer_ / kExitDuration, 0.0f, 1.0f) : 0.0f;

    for (auto& block : ambientBlocks_) {
        if (!block.object) continue;
        const float time = ambientTimer_ * block.speed + block.phase;
        block.object->SetPosition({
            cameraPosition.x + block.baseOffset.x + std::sin(time * 0.8f) * 0.30f,
            cameraPosition.y + block.baseOffset.y + std::sin(time) * 0.48f,
            cameraPosition.z + block.baseOffset.z - exitProgress * 2.0f});
        block.object->SetRotation({time * 0.34f, time * 0.52f, time * 0.27f});
        const float scale = block.scale * (0.88f + 0.12f * std::sin(time * 1.35f)) *
            (1.0f - exitProgress * 0.55f);
        block.object->SetScale({scale, scale, scale});
        Vector4 color = block.color;
        color.w *= 1.0f - exitProgress;
        block.object->SetColor(color);
        block.object->Update();
    }

    const float exitScale = 1.0f - exitProgress;
    UpdateCourseDiorama(cameraPosition, exitScale);
    constexpr float bounceDuration = 0.32f;
    const float bouncePhase = std::clamp((presentationTimer_ - kHeadlineLockTime) / bounceDuration, 0.0f, 1.0f);
    const float bounce = std::sin(bouncePhase * kPi) * (1.0f - bouncePhase);
    for (size_t i = 0; i < letterObjects_.size(); ++i) {
        auto& letter = letterObjects_[i];
        const size_t mirrored = letterObjects_.size() - 1 - i;
        const float order = static_cast<float>((std::min)(
            (std::min)(i, mirrored), kLastLetterOrder));
        const float localTime = presentationTimer_ - kLetterStart - order * kLetterDelay;
        const float progress = std::clamp(localTime / kLetterDuration, 0.0f, 1.0f);
        letter.visible = progress > 0.0f && exitScale > 0.001f;
        if (!letter.visible) continue;
        const float eased = 1.0f - std::pow(1.0f - progress, 3.0f);
        const float side = i < letterObjects_.size() / 2 ? -1.0f : 1.0f;
        constexpr float letterSpacing = 0.88f;
        constexpr float wordGap = 0.40f;
        const bool inFirstWord = i < kCourseLetters;
        const float finalX = (static_cast<float>(i) - (kClearLetterCount - 1) * 0.5f) *
            letterSpacing + (inFirstWord ? -0.5f : 0.5f) * wordGap;
        const Vector3 position{
            cameraPosition.x + finalX * (1.0f + bounce * 0.15f) + side * (1.0f - eased) * 5.2f,
            cameraPosition.y + 1.98f + std::sin(progress * kPi) * 0.18f + bounce * 0.28f,
            cameraPosition.z + 21.0f + (1.0f - eased) * 4.0f};
        const Vector3 rotation{kPi * 0.5f, side * (1.0f - eased) * 1.25f, 0.0f};
        const float scale = (0.70f + eased * 0.30f) * (1.0f + bounce * 0.15f) * exitScale;
        const float alpha = eased * exitScale;
        const auto place = [&](Object3d& object, const Vector3& center, float depth, const Vector4& color) {
            object.SetPosition(center);
            object.SetRotation(rotation);
            object.SetScale({scale, scale * depth, scale});
            object.SetColor(color);
            object.Update();
        };
        // Keep the rim crisp and expose a deeper blue layer below the luminous face.
        for (size_t segment = 0; segment < letter.outline.size(); ++segment) {
            const float angle = 2.0f * kPi * static_cast<float>(segment) / kOutlineDirections;
            const float radius = 0.026f * scale;
            place(*letter.outline[segment],
                {position.x + std::cos(angle) * radius, position.y + std::sin(angle) * radius,
                    position.z + 0.055f * scale}, 1.55f, {0.018f, 0.032f, 0.085f, alpha});
        }
        place(*letter.backing, {position.x + 0.037f * scale, position.y - 0.073f * scale,
            position.z + 0.19f * scale}, 1.65f, {0.07f, 0.24f, 0.45f, alpha});
        const float flash = progress > 0.82f ? (1.0f - progress) / 0.18f : 0.0f;
        place(*letter.face, position, 2.20f, {0.72f + flash * 0.28f, 0.96f, 1.0f, alpha});
    }

    // The first salvo follows the bounce, then the outer cannons and overhead shower fill the screen.
    constexpr Vector4 celebrationColors[] = {
        {1.00f, 0.80f, 0.16f, 1.0f}, {0.16f, 0.94f, 1.00f, 1.0f},
        {1.00f, 0.36f, 0.68f, 1.0f}, {0.70f, 0.50f, 1.00f, 1.0f},
        {0.98f, 0.99f, 1.00f, 1.0f}
    };
    for (size_t i = 0; i < celebrationConfetti_.size(); ++i) {
        auto& piece = celebrationConfetti_[i];
        const bool opening = i < kOpeningSalvoCount;
        const bool shower = i >= kOpeningSalvoCount + kEncoreSalvoCount;
        const size_t local = opening ? i : i - kOpeningSalvoCount - (shower ? kEncoreSalvoCount : 0);
        const size_t lane = local / 2;
        const float delay = opening ? 0.10f : (shower ? kShowerDelay : 0.64f);
        const float scatter = shower
            ? kShowerStagger * static_cast<float>((local * 13) % 23)
            : 0.018f * static_cast<float>(lane % 7);
        const float t = presentationTimer_ - kHeadlineLockTime - delay - scatter;
        const float life = (shower ? kShowerLife : 1.30f) + 0.10f * static_cast<float>(lane % 6);
        piece.visible = t >= 0.0f && t < life && exitScale > 0.001f;
        if (!piece.visible) continue;
        const float side = local % 2 == 0 ? -1.0f : 1.0f;
        const float phase = static_cast<float>(i) * 1.17f;
        float x, y;
        if (shower) {
            const float across = static_cast<float>((local * 29) % kConfettiShowerCount) /
                static_cast<float>(kConfettiShowerCount - 1);
            x = (across - 0.5f) * 18.0f + std::sin(phase + t * 3.0f) * 0.75f * t;
            y = 5.0f + 0.23f * static_cast<float>(lane % 4) -
                (2.8f + 0.35f * static_cast<float>(lane % 6)) * t - 0.85f * t * t;
        } else {
            const float spread = static_cast<float>((lane * 7) % 19) / 18.0f;
            const float lift = 5.4f + 4.7f * static_cast<float>((lane * 11) % 19) / 18.0f;
            // The second pair crosses inward to cover the gap between the first fans.
            x = side * (opening ? (2.8f + (spread * 9.2f - 2.7f) * t)
                                : (8.4f - (1.8f + spread * 8.9f) * t));
            y = (opening ? -1.6f : -2.8f) + lift * t - 3.8f * t * t;
        }
        piece.object->SetPosition({cameraPosition.x + x, cameraPosition.y + y,
            cameraPosition.z + 23.0f + 0.17f * static_cast<float>(lane % 5) - 0.65f * t});
        piece.object->SetRotation({phase + t * 5.3f, phase * 0.83f + t * 7.4f, phase + side * t * 4.2f});
        const float scale = (shower ? 0.28f : 0.36f) + 0.045f * static_cast<float>((lane * 3) % 7);
        piece.object->SetScale({scale, scale * 1.27f, scale});
        Vector4 color = celebrationColors[i % std::size(celebrationColors)];
        color.w = exitScale * std::clamp((life - t) / 0.34f, 0.0f, 1.0f);
        piece.object->SetColor(color);
        piece.object->Update();
    }

    const auto updateResultText = [&](ClearLetter& text, float x, float y,
        float scale, float alpha, float radius, const Vector4& faceColor) {
        text.visible = text.face && text.face->GetModel() && alpha > 0.001f && exitScale > 0.001f;
        if (!text.visible) return;
        scale *= exitScale;
        const Vector3 center{cameraPosition.x + x, cameraPosition.y + y, cameraPosition.z + 21.0f};
        const auto place = [&](Object3d& layer, const Vector3& offset, float depth, const Vector4& color) {
            layer.SetPosition({center.x + offset.x * scale, center.y + offset.y * scale,
                center.z + offset.z * scale});
            layer.SetRotation({kPi * 0.5f, 0.0f, 0.0f});
            layer.SetScale({scale, scale * depth, scale});
            layer.SetColor(color);
            layer.Update();
        };
        for (size_t i = 0; i < text.outline.size(); ++i) {
            const float angle = 2.0f * kPi * static_cast<float>(i) / kOutlineDirections;
            place(*text.outline[i], {std::cos(angle) * radius, std::sin(angle) * radius, 0.035f},
                1.55f, {0.018f, 0.032f, 0.085f, alpha});
        }
        place(*text.backing, {0.020f, -0.039f, 0.115f}, 1.65f, {0.07f, 0.24f, 0.45f, alpha});
        place(*text.face, {}, 2.20f, {faceColor.x, faceColor.y, faceColor.z, alpha});
    };
    const float timeAppear = std::clamp((presentationTimer_ - kHeadlineLockTime - 0.09f) / 0.25f, 0.0f, 1.0f);
    const float currentX = showBestTime_ ? -0.46f : 0.0f;
    updateResultText(timeLabel_, currentX, 0.30f, 0.76f, timeAppear, 0.014f,
        {0.66f, 0.92f, 1.0f, 1.0f});
    // Six identical digit slots, with narrower slots only for punctuation.
    constexpr std::array<float, 8> timeOffsets{-1.72f, -1.14f, -0.72f, -0.30f, 0.28f, 0.70f, 1.12f, 1.70f};
    constexpr float timeRowY = -0.57f;
    for (size_t i = 0; i < timeCharacters_.size(); ++i) {
        const float y = timeRowY - (timeGlyphs_[i] == 11 ? 0.34f : 0.0f);
        updateResultText(timeCharacters_[i], currentX + timeOffsets[i] * exitScale, y, 1.12f, timeAppear, 0.018f,
            {0.96f, 0.99f, 1.0f, 1.0f});
    }
    if (showBestTime_) {
        constexpr float bestX = 3.34f;
        constexpr float bestRatio = 0.72f;
        const float bestAppear = std::clamp((presentationTimer_ - kHeadlineLockTime - 0.25f) / 0.30f, 0.0f, 1.0f);
        updateResultText(bestTimeLabel_, bestX, 0.30f, 0.69f, bestAppear, 0.014f,
            {0.66f, 0.92f, 1.0f, 1.0f});
        for (size_t i = 0; i < bestTimeCharacters_.size(); ++i) {
            const float y = -0.68f - (bestTimeGlyphs_[i] == 11 ? 0.34f * bestRatio : 0.0f);
            updateResultText(bestTimeCharacters_[i], bestX + timeOffsets[i] * bestRatio * exitScale,
                y, 1.12f * bestRatio, bestAppear, 0.018f, {0.84f, 0.95f, 1.0f, 1.0f});
        }
        if (newRecord_) {
            const float reveal = std::clamp((presentationTimer_ - kHeadlineLockTime - 0.55f) / 0.31f, 0.0f, 1.0f);
            const float pop = 1.0f + 0.11f * std::sin(reveal * kPi);
            updateResultText(recordLabel_, bestX, 0.85f, 0.72f * pop, reveal, 0.016f,
                {1.0f, 0.80f, 0.28f, 1.0f});
        }
    }

    const float localTime = presentationTimer_ - kInputDelay;
    const float appear = std::clamp(localTime / 0.35f, 0.0f, 1.0f);
    const float blink = 0.68f + 0.32f * (0.5f + 0.5f * std::sin(localTime * 4.2f));
    updateResultText(prompt_, 0.0f, -1.96f, 0.84f, appear * blink, 0.014f, {0.56f, 0.94f, 1.0f, 1.0f});
}

void ClearPresentationController::UpdateCourseDiorama(const Vector3& eye, float exitScale) {
    const auto ease = [](float value) {
        const float t = std::clamp(value, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    const float show = ease((presentationTimer_ - 0.92f) / 0.40f);
    const float alpha = show * exitScale;
    dioramaVisible_ = alpha > 0.001f;
    goalGlintsVisible_ = false;
    if (!dioramaVisible_) return;
    const float sideY = -2.68f - (1.0f - show) * 0.33f - (1.0f - exitScale) * 0.25f;
    constexpr float left = -5.75f, right = 5.75f;
    const auto place = [&](DioramaPart part, float x, float y, float z,
        const Vector3& scale, const Vector3& rotation, const Vector4& color) {
        auto& object = *diorama_[part];
        object.SetPosition({eye.x + x, eye.y + y, eye.z + z});
        object.SetScale(scale);
        object.SetRotation(rotation);
        object.SetColor({color.x, color.y, color.z, color.w * alpha});
        object.Update();
    };
    place(LeftFloor, left, sideY, 22.8f, {1.32f, 0.74f, 1.52f}, {}, {0.91f, 0.98f, 1, 1});
    place(RightFloor, right, sideY, 22.8f, {1.32f, 0.74f, 1.52f}, {}, {0.91f, 0.98f, 1, 1});

    const float age = presentationTimer_ - kHeadlineLockTime;
    const float jump = std::clamp(age / 0.62f, 0.0f, 1.0f);
    const float hop = 0.80f * 4.0f * jump * (1.0f - jump);
    const size_t pose = age < 0.0f || age >= 0.80f ? 0 : (age < 0.16f ? 1 : (age < 0.62f ? 2 : 3));
    if (runnerPoses_[pose] && diorama_[Runner]->GetModel() != runnerPoses_[pose])
        diorama_[Runner]->SetModel(runnerPoses_[pose]);
    place(Runner, left + 0.24f, sideY + 0.69f + hop, 22.6f,
        {1.22f, 1.22f, 1.22f}, {0, -0.18f, -0.11f * hop}, {1, 1, 1, 1});

    const float gateAge = age - 0.42f;
    const float open = ease(gateAge / 0.36f);
    const float light = ease(gateAge / 0.21f) * (1.0f - ease((gateAge - 0.40f) / 0.64f));
    const Vector3 gateScale{1.08f, 1.08f, 0.90f};
    place(GoalFrame, right + 0.25f, sideY + 0.50f, 22.75f, gateScale, {},
        {0.78f + light * 0.22f, 0.88f + light * 0.12f, 1, 1});
    place(GoalDoor, right + 0.25f + 0.29f * gateScale.x, sideY + 0.50f, 22.75f - 0.24f * gateScale.z,
        gateScale, {0, open * 1.45f, 0}, {0.85f, 0.94f, 1, 1});

    if (course_ == Course::Stage1) {
        place(FallingFloor, left - 1.48f, sideY, 22.8f,
            {0.53f, 0.74f, 1.12f}, {}, {1, 1, 1, 1});
        place(SpringPad, right - 0.68f, sideY + 0.33f, 22.6f,
            {0.54f, 0.54f, 0.54f}, {0, -0.18f, 0}, {1, 1, 1, 1});
    } else if (course_ == Course::Stage2) {
        place(Key, left - 0.71f, sideY + 0.64f + 0.11f * std::sin(age * 3.0f), 22.6f,
            {0.65f, 0.65f, 0.65f}, {0, 0.30f + 0.25f * std::sin(age * 2.0f), 0}, {1, 1, 1, 1});
        place(LockedDoor, right - 0.73f, sideY + 0.48f, 22.94f,
            {0.62f, 0.62f, 0.62f}, {0, -0.22f, 0}, {0.88f, 0.95f, 1, 1});
    }

    goalGlintsVisible_ = light > 0.005f;
    if (goalGlintsVisible_) {
        const float travel = std::clamp(gateAge / 1.04f, 0.0f, 1.0f);
        for (size_t i = 0; i < goalGlints_.size(); ++i) {
            auto& glint = *goalGlints_[i];
            const float angle = kPi * 2.0f * static_cast<float>(i) / goalGlints_.size();
            const float spread = 0.10f + 1.20f * travel;
            glint.SetPosition({eye.x + right + 0.25f + std::cos(angle) * spread,
                eye.y + sideY + 0.63f + std::sin(angle) * spread + 0.20f * travel, eye.z + 22.1f});
            const float scale = (i % 2 == 0 ? 0.28f : 0.16f) * (0.55f + light * 0.45f);
            glint.SetScale({scale, scale, scale});
            glint.SetRotation({0, 0, angle + travel * 1.2f});
            glint.SetColor(i % 2 == 0 ? Vector4{0.54f, 0.95f, 1.0f, light * alpha}
                : Vector4{1.0f, 0.83f, 0.31f, light * alpha});
            glint.Update();
        }
    }
}

void ClearPresentationController::DrawCourseDiorama() const {
    if (!dioramaVisible_) return;
    for (size_t i = LeftFloor; i <= GoalDoor; ++i) diorama_[i]->Draw();
    if (course_ == Course::Stage1) {
        diorama_[FallingFloor]->Draw();
        diorama_[SpringPad]->Draw();
    } else if (course_ == Course::Stage2) {
        diorama_[Key]->Draw();
        diorama_[LockedDoor]->Draw();
    }
    if (goalGlintsVisible_) for (const auto& glint : goalGlints_) glint->DrawParticle();
}

void ClearPresentationController::Draw3D() const {
    if (!active_) return;
    for (const auto& block : ambientBlocks_) if (block.object) block.object->DrawParticle();
    DrawCourseDiorama();
    for (const auto& piece : celebrationConfetti_) if (piece.visible) piece.object->DrawParticle();
    for (const auto& letter : letterObjects_) DrawLayeredText(letter);
    DrawLayeredText(timeLabel_);
    for (const auto& character : timeCharacters_) DrawLayeredText(character);
    DrawLayeredText(bestTimeLabel_);
    for (const auto& character : bestTimeCharacters_) DrawLayeredText(character);
    DrawLayeredText(recordLabel_);
    DrawLayeredText(prompt_);
}

ClearPresentationController::ClearLetter ClearPresentationController::CreateLayeredText(
    const char* fileName) const {
    ClearLetter text;
    text.face = CreateObject("Resources/Clear", fileName);
    text.backing = CreateObject("Resources/Clear", fileName);
    for (auto& segment : text.outline) segment = CreateObject("Resources/Clear", fileName);
    return text;
}

void ClearPresentationController::DrawLayeredText(const ClearLetter& text) {
    if (!text.visible) return;
    text.backing->Draw();
    for (const auto& segment : text.outline) segment->Draw();
    text.face->Draw();
}

bool ClearPresentationController::IsExitComplete() const {
    return active_ && exitActive_ && exitTimer_ >= kExitDuration;
}

std::unique_ptr<Object3d> ClearPresentationController::CreateObject(
    const char* directory, const char* fileName) const {
    auto object = std::make_unique<Object3d>();
    object->Initialize(common_);
    object->SetModel(ModelManager::Load(directory, fileName));
    object->SetEnableLighting(false);
    object->SetEnvironmentTexture(environmentTexture_);
    object->SetEnvironmentCoefficient(0.0f);
    return object;
}

void ClearPresentationController::DrawOverlay(
    ImDrawList* draw, float x, float y, float width, float height) const {
#ifdef USE_IMGUI
    if (!active_ || !draw) return;
    const auto smoothStep = [](float value) {
        const float t = std::clamp(value, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    constexpr int columns = 12;
    constexpr int rows = 7;
    const float blockWidth = width / static_cast<float>(columns);
    const float blockHeight = height / static_cast<float>(rows);
    const float entryOpen = smoothStep((presentationTimer_ - 0.18f) / 0.72f);
    const float exitBuild = exitActive_ ? smoothStep(exitTimer_ / kExitDuration) : 0.0f;
    const float wallAmount = exitActive_ ? exitBuild : 1.0f - entryOpen;

    // Let the stamp rush toward the result sheet, then settle with a single impact.
    constexpr float stampFall = 0.19f;
    const float stampAge = presentationTimer_ - kStampStart;
    const float stampOpacity = 1.0f - exitBuild;
    if (stampAge >= 0.0f && stampOpacity > 0.001f) {
        const float landAge = (std::max)(0.0f, stampAge - stampFall);
        const float fall = std::clamp(stampAge / stampFall, 0.0f, 1.0f);
        const float squash = 1.0f - smoothStep(landAge / 0.16f);
        const float scale = stampAge < stampFall
            ? 1.64f - fall * fall * 0.72f : 1.0f - squash * 0.08f;
        const float base = std::clamp((std::min)(width, height) * 0.066f, 22.0f, 76.0f);
        const float radius = base * scale;
        const ImVec2 anchor{x + width * 0.87f, y + height * 0.17f};
        const ImVec2 center{anchor.x + base * 0.24f * (1.0f - fall),
            anchor.y - base * 0.43f * (1.0f - fall)};
        const float opacity = smoothStep(fall * 2.8f) * stampOpacity;
        const auto ink = [opacity](int r, int g, int b, int a = 255) {
            return IM_COL32(r, g, b, static_cast<int>(a * opacity));
        };
        if (stampAge >= stampFall && landAge < 0.36f) {
            const float wave = landAge / 0.36f;
            const int alpha = static_cast<int>(190.0f * (1.0f - wave) * stampOpacity);
            draw->AddCircle(anchor, base * (1.0f + wave * 0.70f),
                IM_COL32(255, 229, 144, alpha), 48, 2.0f);
        }
        draw->PushClipRect({x, y}, {x + width, y + height}, true);
        draw->AddCircleFilled(center, radius, ink(23, 63, 111, 215), 48);
        draw->AddCircle(center, radius, ink(255, 221, 116), 48, radius * 0.075f);
        draw->AddCircle(center, radius * 0.83f, ink(255, 240, 175, 205), 48, radius * 0.025f);
        const auto point = [&](float px, float py) {
            return ImVec2{center.x + radius * px, center.y + radius * py};
        };
        const ImVec2 tip = point(0.0f, -0.68f);
        const ImVec2 left = point(-0.38f, -0.30f);
        const ImVec2 right = point(0.38f, -0.30f);
        const ImVec2 bottom = point(0.0f, 0.08f);
        const ImVec2 core = point(-0.07f, -0.25f);
        draw->AddTriangleFilled(tip, left, core, ink(191, 247, 255));
        draw->AddTriangleFilled(tip, core, right, ink(74, 205, 250));
        draw->AddTriangleFilled(left, bottom, core, ink(123, 125, 236));
        draw->AddTriangleFilled(core, bottom, right, ink(255, 216, 120));
        const ImVec2 silhouette[] = {tip, right, bottom, left};
        draw->AddPolyline(silhouette, 4, ink(228, 249, 255),
            ImDrawFlags_Closed, (std::max)(1.0f, radius * 0.027f));
        constexpr const char* stampText = "CLEAR";
        const float fontSize = radius * 0.38f;
        ImFont* font = ImGui::GetFont();
        const ImVec2 textSize = font->CalcTextSizeA(fontSize, width, 0.0f, stampText);
        draw->AddText(font, fontSize, {center.x - textSize.x * 0.5f, center.y + radius * 0.13f},
            ink(255, 244, 196), stampText);
        draw->PopClipRect();
    }
    if (wallAmount > 0.001f) {
        for (int row = 0; row < rows; ++row) {
            for (int column = 0; column < columns; ++column) {
                const float centerX = x + (static_cast<float>(column) + 0.5f) * blockWidth;
                const float centerY = y + (static_cast<float>(row) + 0.5f) * blockHeight;
                const float sideX = centerX < x + width * 0.5f ? -1.0f : 1.0f;
                const float sideY = centerY < y + height * 0.5f ? -1.0f : 1.0f;
                const bool horizontal = std::abs(centerX - (x + width * 0.5f)) / width >
                    std::abs(centerY - (y + height * 0.5f)) / height;
                const float travel = (1.0f - wallAmount) * 92.0f;
                const float cx = centerX + (horizontal ? sideX * travel : 0.0f);
                const float cy = centerY + (!horizontal ? sideY * travel : 0.0f);
                const float halfW = blockWidth * 0.50f * wallAmount;
                const float halfH = blockHeight * 0.50f * wallAmount;
                const bool gold = (row + column * 2) % 7 == 0;
                const ImU32 fill = gold ? IM_COL32(245, 185, 55, 245)
                    : IM_COL32(24, 106 + (row % 3) * 12, 145 + (column % 3) * 13, 245);
                draw->AddRectFilled({cx - halfW + 2.0f, cy - halfH + 2.0f},
                    {cx + halfW - 2.0f, cy + halfH - 2.0f}, fill, 3.0f);
                draw->AddRect({cx - halfW + 3.0f, cy - halfH + 3.0f},
                    {cx + halfW - 3.0f, cy + halfH - 3.0f},
                    IM_COL32(139, 241, 255, 210), 3.0f, ImDrawFlags_None, 1.5f);
            }
        }
    }
    const float reveal = std::clamp(presentationTimer_ / 0.72f, 0.0f, 1.0f);
    const float eased = reveal * reveal * (3.0f - 2.0f * reveal);
    const int whiteAlpha = static_cast<int>((1.0f - eased) * 255.0f);
    if (whiteAlpha > 0) {
        draw->AddRectFilled({x, y}, {x + width, y + height},
            IM_COL32(244, 252, 255, whiteAlpha));
    }
#else
    (void)draw; (void)x; (void)y; (void)width; (void)height;
#endif
}
