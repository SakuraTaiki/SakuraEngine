// ============================================================================
// ファイルの役割: 16×16タイル基準のステージ編集、保存・読込、ゲームプレイ実行を統括する。
// 構成上の位置付け: 公開インターフェース、関連データ型、保持する状態を宣言する。
// 実装時の注意: 所有権と初期化順序が分かるよう、実装変更時は対応する.cppとの整合性を保つ。
// ============================================================================
#pragma once

#include <cstdint>
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "MyMath.h"
#include "Object3d.h"
#include "ClearPresentationController.h"
#include "EnemyBehavior.h"
#include "FallingFloorState.h"
#include "StageObjectFactory.h"

class Object3dCommon;
class Model;
class Input;

// Free-position 3D stage editor for a 2.5D game.
class StageEditor {
public:
    static constexpr int kTileSizePixels = 16;
    static constexpr float kTileWorldSize = 1.0f;

    enum class Mode { Editor, GamePlay };
    enum class GameFlowState { Title, Controls, StageSelect, GimmickGuide, IntroCamera, Countdown, Playing, Pause, Clear, GameOver };
    enum class Category { Basic, Gimmick, Enemy, System };
    enum class TileCollisionType { Empty, Solid, OneWay, Ladder, SlopeUpRight, SlopeUpLeft };

    struct ItemDefinition {
        int id = 0;
        const char* name = "";
        Category category = Category::Basic;
        const char* modelDirectory = "";
        const char* modelFile = "";
        Vector4 color{1,1,1,1};
        // defaultScaleはステージ上の論理サイズ。モデル固有の見た目補正とは分離する。
        Vector3 defaultScale{1,1,1};
        Vector3 modelOffset{};
        Vector3 modelRotation{};
        Vector3 modelScale{1,1,1};
        Vector3 colliderScale{1,1,1};
    };

    struct Placement {
        uint32_t id = 0;
        int itemId = 0;
        Vector3 position{};
        Vector3 rotation{};
        Vector3 scale{1,1,1};
        int variant = 0;
        Vector3 moveOffset{0,3,0};
    };

    void Initialize(Object3dCommon* common, uint32_t environmentTexture, float environmentCoefficient);
    void Finalize();
    void Update(Input* input);
    void Draw3D();
    void Draw();
    void DrawGameView(float rectX, float rectY, float rectWidth, float rectHeight);

    bool IsEditingGameView() const { return mode_ == Mode::Editor; }
    bool IsGamePlayMode() const { return mode_ == Mode::GamePlay; }
    // ゲームビュー上にマウスカーソルがある時だけ、カメラ操作を許可するために使用する。
    // StageEditorのメニュー上でホイールを回した際、ステージまでズームする誤操作を防ぐ。
    bool IsGameViewHovered() const { return gameViewHovered_; }
    bool IsActive() const { return active_; }
    void SetActive(bool active) {
        active_ = active;
        if (!active_) {
            gameViewHovered_ = false;
        }
    }
    void ToggleMode();

    int GetStageWidthInTiles() const { return stageWidth_; }
    int GetStageHeightInTiles() const { return stageHeight_; }
    const Vector3& GetPlayerPosition() const { return playerPosition_; }
    // タイトル後のステージ紹介カメラで使用する状態と注目位置。
    bool IsIntroCameraActive() const { return gameFlowState_ == GameFlowState::IntroCamera; }
    bool IsClearPresentationActive() const {
        return mode_ == Mode::GamePlay && gameFlowState_ == GameFlowState::Clear;
    }
    float GetIntroCameraProgress() const;
    float GetIntroCameraStartX() const;
    float GetIntroCameraGoalX() const;
    int GetTileAt(int gridX, int gridY) const;
    bool IsSolidTile(int gridX, int gridY) const;
    TileCollisionType GetTileCollisionType(int gridX, int gridY) const;
    static Vector3 GridToWorld(int gridX, int gridY, float z = 0.0f);

private:
    struct TitleStartParticle {
        std::unique_ptr<Object3d> object;
        Vector3 position{};
        Vector3 velocity{};
        Vector4 color{1.0f, 1.0f, 1.0f, 1.0f};
        float age = 0.0f;
        float lifetime = 0.8f;
        float fadeDelay = 0.0f;
        float baseScale = 0.12f;
        float rotationSpeed = 0.0f;
    };

    // Release版タイトルの背景を漂う球体と、その表面をかすめる光。
    struct TitleAmbientBlock {
        std::unique_ptr<Object3d> object;
        std::unique_ptr<Object3d> highlight;
        Vector3 baseOffset{};
        Vector4 color{1.0f, 1.0f, 1.0f, 1.0f};
        float phase = 0.0f;
        float speed = 1.0f;
        float scale = 1.0f;
    };

    // ミス時にプレイヤーを分解・再構築して見せる小型ブロック。
    struct RespawnEffectBlock {
        std::unique_ptr<Object3d> object;
        Vector3 direction{};
        Vector3 assemblyOffset{};
        Vector4 color{1.0f, 1.0f, 1.0f, 1.0f};
        float rotationSpeed = 1.0f;
    };

    struct Snapshot {
        std::vector<int> tiles;
        std::vector<Placement> placements;
        uint32_t nextId = 1;
    };

    void DrawModeSwitcher();
    void DrawPalette();
    void DrawTransformPanel();
    void DrawFilePanel();
    void DrawPlaylistManager();
    void DrawSelectedItemSettings();
    void HandleEditorInput(
        float rectX,
        float rectY,
        float rectWidth,
        float rectHeight
    );
    void DrawGridOverlay(float rectX, float rectY, float rectWidth, float rectHeight);
    void BeginPrismTransition(std::function<void()> onCovered);
    void UpdatePrismTransition(float deltaTime);
    void UpdateFallingFloorHint(float deltaTime);
    void CloseFallingFloorHint();
    float fallingFloorHintTime_ = 0.0f;
    bool fallingFloorHintSeen_ = false;
    bool MouseToGrid(
        float mouseX,
        float mouseY,
        float rectX,
        float rectY,
        float rectWidth,
        float rectHeight,
        int& gridX,
        int& gridY
    ) const;

    void SetMode(Mode mode);
    void ResetPlayer();
    void ResetRuntimeState();
    void RespawnPlayer(bool damaged = false);
    void RestoreDefeatedEnemies();
    void BeginRespawnEffect(bool fellOutOfStage);
    void UpdateRespawnEffect(float deltaTime);
    void ChangePlayerLives(int amount);
    void UpdatePlayer(Input* input);
    void UpdatePlayerFacingVisual(float moveInput, float deltaTime);
    void ApplyPlayerVisualTransform();
    void UpdatePlayerMotionVisual(float horizontalDistance, bool landed, bool dashing,
        bool climbing, float deltaTime);
    void UpdateGameFlow(Input* input);
    void OpenGimmickGuide(bool fromPlaying);
    void SetRespawnFromPlacement(size_t index);
    std::unique_ptr<Object3d> CreateUnlitObject(Model* model) const;
    void EmitTitleStartParticles(bool fromGate = false);
    void UpdateScreenParticles(float deltaTime);
    void EmitParticleBurst(const char* asset, const Vector3& origin, const Vector4& color, int count,
        float speed, float scale, float upwardBias, float lifetime);
    void EmitCountdownImpactParticles(int count);
    void UpdateTitleStartParticles(float deltaTime);
    void UpdateGoalPreviewEffect();
    void UpdateRuntimeObjects(float deltaTime);
    void UpdateEnemies(float deltaTime);
    void UpdateGimmickCollisions(Input* input, float deltaTime);
    void ResolvePlacedSolidCollisions(float previousPlayerBottom);
    void TryStompEnemy(float previousPlayerBottom);
    bool IsPlayerOverlappingPlacement(size_t index, float padding = 0.0f) const;
    bool IsRuntimePlacementActive(size_t index) const;
    Vector3 GetRuntimePlacementPosition(size_t index) const;
    void ShowRuntimeMessage(const std::string& message, float seconds = 1.5f);
    bool SaveProgressAt(size_t placementIndex);
    bool LoadSavedProgress();
    void RefreshSaveDataAvailability();
    void MovePlayerHorizontal(float amount);
    void MovePlayerVertical(float amount);
    bool IsCollisionSolid(int gridX, int gridY) const;
    bool IsPlacementBlocked(const Vector3& position, float halfX, float halfY) const;
    float GetFallingFloorTop(size_t index) const;
    void PlaceItem();
    void RemoveNearest();
    void RotateCursor();
    void PaintTile(int gridX, int gridY);
    void EraseTile(int gridX, int gridY);
    bool IsTileItem(int itemId) const;
    int TileIndex(int gridX, int gridY) const;
    int FindNearestPlacement(float maxDistance) const;
    const ItemDefinition* FindItem(int id) const;
    std::vector<int> GetVisibleGimmickGuideEntries() const;
    std::vector<int> GetVisibleGimmickGuideCategories() const;
    std::vector<int> GetGimmickGuideEntriesForCategory(int category) const;

    std::unique_ptr<Object3d> CreateObject(const Placement& placement) const;
    Vector3 GetPlacementModelPosition(
        const Placement& placement,
        const Vector3& logicalPosition) const;
    Vector3 GetPlacementModelRotation(const Placement& placement) const;
    Vector3 GetPlacementModelScale(const Placement& placement) const;
    Vector3 GetPlacementHalfExtents(const Placement& placement) const;
    void ApplyPlacementVisualTransform(
        Object3d* object,
        const Placement& placement,
        const Vector3& logicalPosition) const;
    void RebuildObjects();
    void UpdateCursorObject();

    Snapshot MakeSnapshot() const;
    void PushUndo();
    void Undo();
    void Redo();

    void NewStage();
    bool SaveAsNewStage();
    // 現在ロードしているステージファイルへ、編集内容を上書き保存する。
    bool SaveCurrentStage();
    // 新規保存と上書き保存で共通利用する、ステージJSONの書き込み処理。
    bool SaveStageToPath(const std::string& path, const std::string& successMessage);
    bool LoadStage(const std::string& path);
    // 指定したステージJSONを安全性を確認したうえで削除する。
    bool DeleteStageFile(const std::string& path);
    void RefreshStageFiles();
    void LoadPlaylist();
    void SavePlaylist();
    std::string MakeUniqueStagePath() const;
    static std::string SanitizeFileName(const std::string& value);

    Object3dCommon* object3dCommon_ = nullptr;
    uint32_t environmentTexture_ = 0;
    float environmentCoefficient_ = 0.0f;
    std::unique_ptr<StageObjectFactory> stageObjectFactory_;

    Mode mode_ = Mode::Editor;
    Category category_ = Category::Basic;
    int selectedItemId_ = 1;
    uint32_t nextPlacementId_ = 1;

    Vector3 cursorPosition_{0.0f, 2.0f, 0.0f};
    Vector3 cursorRotation_{};
    Vector3 cursorScale_{1.0f, 1.0f, 1.0f};
    float cursorMoveSpeed_ = 4.0f;
    bool gameViewHovered_ = false;
    bool active_ = true;

    std::vector<Placement> placements_;
    std::vector<int> tiles_;
    std::vector<std::unique_ptr<Object3d>> tileObjects_;
    std::vector<std::unique_ptr<Object3d>> objects_;
    std::unique_ptr<Object3d> cursorObject_;
    std::unique_ptr<Object3d> cursorFrameObject_;
    std::unique_ptr<Object3d> playerObject_;
    std::unique_ptr<Object3d> goalDoorObject_;
    std::unique_ptr<Object3d> goalPreviewArrowObject_;
    std::unique_ptr<Object3d> goalPreviewLabelObject_;
    // 1文字ずつ奥から登場させる「PRISM PASSAGE」の3Dブロック文字。
    std::vector<std::unique_ptr<Object3d>> titleLetterObjects_;
    float titleLetterAnimationTimer_ = 0.0f;
    // ゲーム名の下で点滅する「PRESS ENTER」の3Dブロック文字。
    std::unique_ptr<Object3d> titlePromptObject_;
    Vector2 titlePromptZRange_{};
    std::unique_ptr<Object3d> stageSelectStage1Object_;
    std::unique_ptr<Object3d> controlsScreenObject_;
    std::unique_ptr<Object3d> stageSelectStage2Object_;
    float stageSelectPulseTimer_ = 0.0f;
    std::vector<std::unique_ptr<Object3d>> stageLockLinks_;
    std::unique_ptr<Object3d> stageLockBody_;
    std::unique_ptr<Object3d> stageLockShackle_;
    void UpdateStageLockVisual(const Vector3& eye);
    bool stageTwoUnlocked_ = false;
    float stageTwoUnlockTime_ = 0.0f;
    // ステージ開始前とプレイ中TAB表示で共用するギミック一覧。
    bool gimmickGuideFromPlaying_ = false;
    bool gimmickGuideCategoryFocused_ = true;
    int selectedGimmickGuideCategory_ = 0;
    int selectedGimmickGuideEntry_ = 0;
    float gimmickGuidePulseTimer_ = 0.0f;
    // 選択中の大型プレビューとは別に、下部一覧へ同じモデルを表示するための複製。
    std::vector<std::unique_ptr<Object3d>> gimmickGuideIconObjects_;
    std::vector<std::unique_ptr<Object3d>> gimmickGuideThumbnailObjects_;
    std::vector<std::unique_ptr<Object3d>> gimmickGuideTextObjects_;
    std::vector<Vector2> gimmickGuideTextZRanges_;
    std::vector<Vector2> gimmickGuideCategoryZRanges_;
    std::vector<std::unique_ptr<Object3d>> gimmickGuideTextOutlineObjects_;
    void UpdateGimmickGuideTextOutline(size_t slot, Object3d& label, float width);
    void DrawGimmickGuideText(size_t slot, Object3d& label);
    std::vector<std::unique_ptr<Object3d>> gimmickGuideCategoryObjects_;
    std::array<std::unique_ptr<Object3d>, 3> gimmickGuideHeaderObjects_;
    std::array<Vector2, 3> gimmickGuideHeaderZRanges_{};
    std::unique_ptr<Object3d> pauseRestartObject_;
    std::unique_ptr<Object3d> pauseBackToSelectObject_;
    // プレイ中の進行状況を示す3D目標文字。鍵の取得前後で表示を切り替える。
    std::unique_ptr<Object3d> objectivePickupKeyObject_;
    std::unique_ptr<Object3d> objectiveReachGoalObject_;
    Vector2 objectivePickupKeyZRange_{};
    Vector2 objectiveReachGoalZRange_{};
    // ステージ紹介カメラ中に表示するBlender製3D見出し。
    std::unique_ptr<Object3d> stagePreviewObject_;
    // モデル、タイマー、入力受付、描画を専用クラス内へ隠蔽する。
    ClearPresentationController clearPresentation_;
    bool objectiveShowsPickupKey_ = false;
    bool objectiveStateInitialized_ = false;
    float objectiveTransitionTimer_ = 0.0f;
    GameFlowState pauseReturnState_ = GameFlowState::Playing;
    int selectedPauseOption_ = 0;
    float pauseMenuPulseTimer_ = 0.0f;
    // 開始カウント用の立体ブロック数字。添字0から「1」「2」「3」の順で保持する。
    std::vector<std::unique_ptr<Object3d>> countdownDigitObjects_;
    std::vector<TitleStartParticle> titleStartParticles_;
    GameFlowState particleScreen_ = GameFlowState::Playing;
    float screenParticleTimer_ = 0.0f;
    unsigned screenParticleStep_ = 0;
    std::vector<TitleAmbientBlock> titleAmbientBlocks_;
    float titleAmbientBlockTimer_ = 0.0f;
    std::vector<std::unique_ptr<Object3d>> titleDioramaTiles_;
    std::unique_ptr<Object3d> titleDioramaGate_;
    std::unique_ptr<Object3d> titleDioramaDoor_;
    float titleGateTransition_ = 0.0f;
    float prismTransitionTime_ = 0.0f;
    bool prismTransitionActive_ = false;
    std::function<void()> prismTransitionOnCovered_;
    std::unique_ptr<Object3d> titleDioramaRunner_;
    std::unique_ptr<Object3d> titleDioramaJet_;
    float titleDioramaTime_ = 0.0f;
    bool titleDioramaJetVisible_ = false;
    void UpdateTitleDiorama(float deltaTime);
    std::vector<RespawnEffectBlock> respawnEffectBlocks_;
    bool respawnEffectActive_ = false;
    bool respawnEffectFromFall_ = false;
    float respawnEffectTimer_ = 0.0f;
    Vector3 respawnEffectOrigin_{};
    // 分解側と再構築側をそれぞれ約1秒長く見せる。
    static constexpr float kRespawnEffectDuration = 3.05f;

    Vector3 playerPosition_{1.5f, 2.5f, 0.0f};
    Vector3 playerVelocity_{};
    // +1を右向き、-1を左向きとして保持する。横幅を反転させず、
    // Y軸回転で背中を経由する立体的な方向転換を行う。
    int playerFacingDirection_ = 1;
    int playerFacingTarget_ = 1;
    float playerFacingAngle_ = 0.0f;
    float playerTurnStartAngle_ = 0.0f;
    float playerTurnTargetAngle_ = 0.0f;
    float playerTurnTimer_ = 0.18f;
    float playerTurnLean_ = 0.0f;
    float playerStepPhase_ = 0.0f;
    float playerLandingTime_ = 0.0f;
    float playerJumpBoostTime_ = 0.0f;
    bool playerVerticalJump_ = false;
    float playerMotionBob_ = 0.0f;
    float playerMotionLean_ = 0.0f;
    float playerMotionStretch_ = 0.0f;
    static constexpr int kPlayerWalkPoseCount = 12;
    Model* playerIdleModel_ = nullptr;
    Model* playerWalkModels_[kPlayerWalkPoseCount]{};
    Model* playerJumpModel_ = nullptr;
    Model* playerJumpBoostModel_ = nullptr;
    Model* playerJumpMidModel_ = nullptr;
    Model* playerVerticalJumpModel_ = nullptr;
    Model* playerVerticalBoostModel_ = nullptr;
    Model* playerVerticalMidModel_ = nullptr;
    Model* playerFallModel_ = nullptr;
    Model* playerLandModel_ = nullptr;
    static constexpr float kPlayerTurnDuration = 0.18f;
    static constexpr float kPlayerHalfSize = 0.5f;
    // 縦のサイズは維持し、1マス幅の落下床へ隣のタイルに引っかからず降りられるようにする。
    static constexpr float kPlayerTileHalfWidth = 0.36f;
    PlayerTuning playerTuning_{};
    EnemyTuning enemyTuning_{};
    // ステージの床はY=0以上に配置されるため、床より十分下に落ちた位置を
    // 強制復帰ラインとする。カメラの投影結果に依存せず、必ず落下を検出できる。
    static constexpr float kPlayerFallLimitY = -3.0f;
    bool playerGrounded_ = false;
    size_t supportingFallingFloor_ = static_cast<size_t>(-1);
    bool airDashUsed_ = false;
    int airDashFrames_ = 0;
    float airDashDirection_ = 1.0f;
    float airDashReadyFlash_ = 0.0f;
    void EmitAirDashTrail();
    Vector3 playerRespawnPosition_{1.5f,2.5f,0.0f};
    std::vector<uint8_t> runtimePlacementActive_;
    std::vector<uint8_t> runtimePlacementTouching_;
    std::vector<Vector3> runtimePlacementPositions_;
    // 各敵の状態と振る舞いは基底クラス経由で保持し、敵種別の分岐を外へ漏らさない。
    std::vector<std::unique_ptr<EnemyBehavior>> runtimeEnemyBehaviors_;
    std::vector<std::unique_ptr<FallingFloorBehavior>> runtimeFallingFloors_;
    // ジャンプパッドごとの踏み込み・反発アニメーション残り時間。
    std::vector<float> runtimeJumpPadTimers_;
    // Checkpoint / Save Pointが一度使用されたかを配置インデックス単位で保持する。
    std::vector<uint8_t> runtimeSavePointUsed_;
    std::vector<uint8_t> runtimeTileActive_;
    float runtimeTime_ = 0.0f;
    uint64_t clearPlayFrames_ = 0;
    float playerFlashTimer_ = 0.0f;
    float playerDamageCooldown_ = 0.0f;
    float runtimeMessageTimer_ = 0.0f;
    float doorCooldown_ = 0.0f;
    // 最後の残機を失った後の専用画面と入力解禁タイミングを管理する。
    float gameOverTimer_ = 0.0f;
    bool gameOverExitActive_ = false;
    float gameOverExitTimer_ = 0.0f;
    static constexpr float kGameOverInputDelay = 1.75f;
    static constexpr float kGameOverExitDuration = 0.72f;
    // タイトルからゲームへ移る際のフェード演出を管理する。
    float startTransitionTimer_ = 0.0f;
    bool startTransitionActive_ = false;
    bool startTransitionContinue_ = false;
    // ブロック壁の構築、ロード表示、ステージ側への開放を独立した区間で管理する。
    static constexpr float kStartTransitionBuildDuration = 1.2f;
    static constexpr float kStartTransitionLoadingDuration = 0.8f;
    static constexpr float kStartTransitionOpenDuration = 1.2f;
    static constexpr float kStartTransitionDuration =
        kStartTransitionBuildDuration + kStartTransitionLoadingDuration +
        kStartTransitionOpenDuration;
    // スタートからゴールを紹介して戻るカメラ演出の経過時間。
    float introCameraTimer_ = 0.0f;
    static constexpr float kIntroCameraDuration = 5.0f;
    // 起動後の初回だけは紹介を必須にし、以降は入力で短縮できるようにする。
    bool introCameraSeen_ = false;
    // スタート地点へ帰還した後に開始する3カウントの経過時間。
    float startCountdownTimer_ = 0.0f;
    static constexpr float kStartCountdownDuration = 3.0f;
    int countdownImpactBeat_ = -1;
    bool countdownImpactEmitted_ = false;
    // 操作開始と同時に大きく表示し、外向きのリングとともに消えるGO演出。
    float startGoTimer_ = 0.0f;
    static constexpr float kStartGoDuration = 0.75f;
    // タイトル決定に使った入力がプレイ開始時のジャンプへ持ち越されるのを防ぐ。
    bool suppressStartJumpUntilReleased_ = false;
    // 右上HUDへ表示する残機。変化量と対象スロットを保持して増減を短く強調する。
    static constexpr int kMaxPlayerLives = 3;
    int playerLives_ = kMaxPlayerLives;
    int lifeChangeAmount_ = 0;
    int lifeChangedSlot_ = -1;
    float lifeChangeTimer_ = 0.0f;
    static constexpr float kLifeChangeDuration = 0.9f;
    // 左下の操作HUD。プレイ開始10秒後は薄くし、A/D/SPACE入力中だけ再び強調する。
    float movementHudPlayingTime_ = 0.0f;
    bool movementKeyA_ = false;
    bool movementKeyD_ = false;
    bool movementKeySpace_ = false;
    bool movementKeyShift_ = false;
    bool movementButtonRb_ = false;
    std::string runtimeMessage_;
    int collectedStars_ = 0;
    int collectedBubbles_ = 0;
    int keyCount_ = 0;
    bool pSwitchActive_ = false;
    bool onOffActive_ = true;
    bool goalReached_ = false;
    float goalFireworkTime_ = 0.0f;
    int goalFireworkCue_ = 0;
    Vector3 goalFireworkOrigin_{};
    size_t goalFireworkPlacement_ = static_cast<size_t>(-1);
    Vector3 goalEntryStart_{};
    void UpdateGoalEntry();
    void UpdateGoalFireworks(float deltaTime);
    GameFlowState gameFlowState_ = GameFlowState::Title;
    // Release版ステージセレクトで選択しているカード（0: Stage 1, 1: Stage 2）。
    int selectedReleaseStage_ = 0;
    float titlePromptBlinkTimer_ = 0.0f;
    bool hasSaveData_ = false;
    static constexpr const char* kProgressSavePath = "SaveData/stage_progress.json";

    std::vector<Snapshot> undoStack_;
    std::vector<Snapshot> redoStack_;
    std::vector<std::string> stageFiles_;
    int selectedStageFile_ = -1;
    // 削除確認ポップアップを開いている間、対象ファイルを固定して保持する。
    std::string pendingDeleteFile_;
    std::vector<std::string> campaignFiles_;
    std::vector<std::string> availableFiles_;
    int selectedCampaignIndex_ = -1;
    int selectedAvailableIndex_ = -1;

    int stageWidth_ = 200;
    static constexpr int kMinStageHeight = 48;
    int stageHeight_ = kMinStageHeight;
    int stageDepth_ = 1;
    int lastPaintGridX_ = -1;
    int lastPaintGridY_ = -1;
    bool showGrid_ = true;
    int selectedDoorId_ = 1;
    int selectedSwitchId_ = 1;
    int selectedTimedGroupId_ = 1;
    int selectedTimedOrderId_ = 0;
    int selectedConveyorDirection_ = 1;
    Vector3 movingFloorOffset_{0,3,0};

    std::string stageName_ = "stage_01";
    std::string currentFile_;
    std::string status_ = "準備完了";
};
