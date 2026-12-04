#include "FallingFloorState.h"

#include <cmath>

namespace {
constexpr float kRestoreDepth = 0.85f;
constexpr float kRestoreDuration = 0.60f;
class WaitingState final : public FallingFloorState {
public:
    FallingFloorUpdateResult Update(
        const FallingFloorUpdateContext& context) override {
        FallingFloorUpdateResult result{};
        result.position = context.spawnPosition;
        result.nextPhase = FallingFloorPhase::Waiting;
        if (context.playerStanding) {
            result.transitionRequested = true;
            result.nextPhase = FallingFloorPhase::Warning;
            result.warningStarted = true;
        }
        return result;
    }

    FallingFloorPhase GetPhase() const override {
        return FallingFloorPhase::Waiting;
    }
};

class WarningState final : public FallingFloorState {
public:
    FallingFloorUpdateResult Update(
        const FallingFloorUpdateContext& context) override {
        FallingFloorUpdateResult result{};
        result.position = context.spawnPosition;
        // 一度踏んで警告状態に入った床は、プレイヤーが離れても落下する。
        timer_ -= context.deltaTime;
        result.visualOffsetX = std::sin(context.runtimeTime * 55.0f) * 0.035f;
        result.nextPhase = FallingFloorPhase::Warning;
        result.visualFile = "falling_ruin_warning.obj";
        if (timer_ <= 0.0f) {
            result.transitionRequested = true;
            result.nextPhase = FallingFloorPhase::Falling;
        }
        return result;
    }

    FallingFloorPhase GetPhase() const override {
        return FallingFloorPhase::Warning;
    }

private:
    float timer_ = 0.5f;
};

class FallingState final : public FallingFloorState {
public:
    FallingFloorUpdateResult Update(
        const FallingFloorUpdateContext& context) override {
        FallingFloorUpdateResult result{};
        result.fallStarted = velocity_ == 0.0f;
        velocity_ -= 18.0f * context.deltaTime;
        result.position = context.currentPosition;
        result.position.y += velocity_ * context.deltaTime;
        result.nextPhase = FallingFloorPhase::Falling;
        result.visualFile = "falling_ruin_broken.obj";
        if (result.position.y < -3.0f) {
            result.collisionEnabled = false;
            result.transitionRequested = true;
            result.nextPhase = FallingFloorPhase::Hidden;
        }
        return result;
    }

    FallingFloorPhase GetPhase() const override {
        return FallingFloorPhase::Falling;
    }

private:
    float velocity_ = 0.0f;
};

class HiddenState final : public FallingFloorState {
public:
    FallingFloorUpdateResult Update(
        const FallingFloorUpdateContext& context) override {
        timer_ -= context.deltaTime;
        FallingFloorUpdateResult result{};
        result.position = context.spawnPosition;
        result.nextPhase = FallingFloorPhase::Hidden;
        result.collisionEnabled = false;
        if (timer_ <= 0.0f) {
            result.transitionRequested = true;
            result.nextPhase = FallingFloorPhase::Restoring;
            result.position.y -= kRestoreDepth;
        }
        return result;
    }

    FallingFloorPhase GetPhase() const override {
        return FallingFloorPhase::Hidden;
    }

private:
    float timer_ = 1.0f;
};

class RestoringState final : public FallingFloorState {
public:
    FallingFloorUpdateResult Update(const FallingFloorUpdateContext& context) override {
        elapsed_ += context.deltaTime;
        FallingFloorUpdateResult result{};
        result.position = context.spawnPosition;
        if (elapsed_ >= kRestoreDuration) {
            result.nextPhase = FallingFloorPhase::Waiting;
            result.transitionRequested = true;
        } else {
            const float t = elapsed_ / kRestoreDuration;
            const float remaining = 1.0f - t;
            result.position.y -= kRestoreDepth * remaining * remaining;
            result.nextPhase = FallingFloorPhase::Restoring;
            result.collisionEnabled = false;
        }
        return result;
    }

    FallingFloorPhase GetPhase() const override { return FallingFloorPhase::Restoring; }

private:
    float elapsed_ = 0.0f;
};

std::unique_ptr<FallingFloorState> CreateState(FallingFloorPhase phase) {
    switch (phase) {
    case FallingFloorPhase::Waiting:
        return std::make_unique<WaitingState>();
    case FallingFloorPhase::Warning:
        return std::make_unique<WarningState>();
    case FallingFloorPhase::Falling:
        return std::make_unique<FallingState>();
    case FallingFloorPhase::Hidden:
        return std::make_unique<HiddenState>();
    case FallingFloorPhase::Restoring:
        return std::make_unique<RestoringState>();
    }
    return std::make_unique<WaitingState>();
}
}

FallingFloorBehavior::FallingFloorBehavior()
    : state_(CreateState(FallingFloorPhase::Waiting)) {}

FallingFloorUpdateResult FallingFloorBehavior::Update(
    const FallingFloorUpdateContext& context) {
    FallingFloorUpdateResult result = state_->Update(context);
    if (result.transitionRequested) ChangeState(result.nextPhase);
    return result;
}

bool FallingFloorBehavior::IsCollisionEnabled() const {
    return state_ && state_->GetPhase() != FallingFloorPhase::Hidden &&
        state_->GetPhase() != FallingFloorPhase::Restoring;
}

FallingFloorPhase FallingFloorBehavior::GetPhase() const {
    return state_ ? state_->GetPhase() : FallingFloorPhase::Waiting;
}

void FallingFloorBehavior::ChangeState(FallingFloorPhase phase) {
    state_ = CreateState(phase);
}
