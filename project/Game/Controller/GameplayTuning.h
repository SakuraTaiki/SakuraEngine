#pragma once

// JSONがない場合も従来のゲームバランスで起動する。
struct PlayerTuning {
    float moveSpeed = 6.0f;
    float climbSpeed = 3.75f;
    float jumpSpeed = 9.0f;
    float gravity = 24.0f;
    float airDashSpeed = 15.0f;
    int airDashFrames = 9;
};

struct EnemyTuning {
    float walkerSpeed = 1.6f;
    float flyerHorizontalRange = 2.0f;
    float flyerVerticalRange = 0.65f;
    float chaserDetectDistance = 7.0f;
    float chaserLoseDistance = 9.0f;
    float chaserPursuitSpeed = 2.6f;
    float chaserReturnSpeed = 1.4f;
};
