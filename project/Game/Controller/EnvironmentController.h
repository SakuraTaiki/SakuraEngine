// ============================================================================
// ファイルの役割: 環境マップやライティング係数など、シーン環境設定を管理する。
// 構成上の位置付け: 公開インターフェース、関連データ型、保持する状態を宣言する。
// 実装時の注意: 所有権と初期化順序が分かるよう、実装変更時は対応する.cppとの整合性を保つ。
// ============================================================================
#pragma once

#include <cstdint>

class EnvironmentController {
public:
    bool DrawImGui();

    uint32_t GetEnvironmentTextureHandle() const {
        return 0;
    }

    float GetEnvironmentCoefficient() const {
        return 0.0f;
    }

};
