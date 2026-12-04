#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "MyMath.h"
#include "Object3d.h"

class Camera;
class Object3dCommon;
struct ImDrawList;

// クリア画面に必要な状態と操作をまとめ、StageEditorから内部実装を隠す。
class ClearPresentationController final {
public:
    enum class Course { Other, Stage1, Stage2 };
    void Initialize(Object3dCommon* common, uint32_t environmentTexture);
    void Finalize();

    void Start(uint64_t elapsedCentiseconds, Course course,
        const std::optional<uint64_t>& bestCentiseconds, bool newRecord);
    void Reset();
    void Update(float deltaTime, const Camera* camera, bool enterTriggered);
    void Draw3D() const;
    void DrawOverlay(ImDrawList* draw, float x, float y, float width, float height) const;

    bool IsActive() const { return active_; }
    bool IsExitComplete() const;

private:
    struct AmbientBlock {
        std::unique_ptr<Object3d> object;
        Vector3 baseOffset{};
        Vector4 color{1.0f, 1.0f, 1.0f, 1.0f};
        float phase = 0.0f;
        float speed = 1.0f;
        float scale = 1.0f;
    };

    std::unique_ptr<Object3d> CreateObject(const char* directory, const char* fileName) const;

    Object3dCommon* common_ = nullptr;
    uint32_t environmentTexture_ = 0;
    static constexpr size_t kOutlineDirections = 8;
    struct ClearLetter {
        std::unique_ptr<Object3d> face;
        std::unique_ptr<Object3d> backing;
        std::array<std::unique_ptr<Object3d>, kOutlineDirections> outline;
        bool visible = false;
    };
    ClearLetter prompt_;
    ClearLetter timeLabel_;
    ClearLetter bestTimeLabel_;
    ClearLetter recordLabel_;
    std::array<ClearLetter, 8> timeCharacters_;
    std::array<ClearLetter, 8> bestTimeCharacters_;
    std::array<Model*, 12> timeModels_{};
    std::array<unsigned, 8> timeGlyphs_{};
    std::array<unsigned, 8> bestTimeGlyphs_{};
    void SetTimeGlyphs(uint64_t elapsedCentiseconds, std::array<unsigned, 8>& glyphs,
        std::array<ClearLetter, 8>& characters);
    bool showBestTime_ = false;
    bool newRecord_ = false;
    ClearLetter CreateLayeredText(const char* fileName) const;
    static void DrawLayeredText(const ClearLetter& text);
    void UpdateCourseDiorama(const Vector3& eye, float exitScale);
    void DrawCourseDiorama() const;
    enum DioramaPart : size_t { LeftFloor, RightFloor, Runner, GoalFrame, GoalDoor,
        FallingFloor, SpringPad, Key, LockedDoor, DioramaPartCount };
    std::array<std::unique_ptr<Object3d>, DioramaPartCount> diorama_;
    std::array<std::unique_ptr<Object3d>, 8> goalGlints_;
    std::array<Model*, 4> runnerPoses_{};
    Course course_ = Course::Other;
    bool dioramaVisible_ = false;
    bool goalGlintsVisible_ = false;
    std::vector<ClearLetter> letterObjects_;
    std::vector<AmbientBlock> ambientBlocks_;
    struct ConfettiPiece {
        std::unique_ptr<Object3d> object;
        bool visible = false;
    };
    std::vector<ConfettiPiece> celebrationConfetti_;
    bool active_ = false;
    bool exitActive_ = false;
    float presentationTimer_ = 0.0f;
    float ambientTimer_ = 0.0f;
    float exitTimer_ = 0.0f;

    static constexpr float kInputDelay = 1.65f;
    static constexpr float kExitDuration = 0.85f;
};
