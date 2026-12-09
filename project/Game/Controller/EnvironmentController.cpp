// ============================================================================
// ファイルの役割: 環境マップやライティング係数など、シーン環境設定を管理する。
// 構成上の位置付け: ヘッダーで宣言した機能を実装し、外部公開する責務と内部処理を分離する。
// 実装時の注意: GPU・ファイル・入力など外部状態を扱う処理では、初期化済みかと失敗時の戻り値を確認する。
// ============================================================================
#include "EnvironmentController.h"
#ifdef USE_IMGUI
#include "externals/imgui/imgui.h"
#endif

bool EnvironmentController::DrawImGui() {
#ifdef USE_IMGUI
    ImGui::TextDisabled("No environment map");
#endif
    return false;
}
