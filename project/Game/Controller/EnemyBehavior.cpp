#include "EnemyBehavior.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr float kPi = 3.14159265358979323846f;

class DirectionalEnemyBehavior : public EnemyBehavior {
public:
    explicit DirectionalEnemyBehavior(float initialDirection)
        : direction_(initialDirection >= 0.0f ? 1.0f : -1.0f),
          facingAngle_(direction_ > 0.0f ? 0.0f : kPi) {}

    bool UsesFacingRotation() const override { return true; }
    float GetFacingAngle() const override { return facingAngle_; }

protected:
    void SetDirection(float direction) {
        if (std::abs(direction) > 0.0001f) direction_ = direction > 0.0f ? 1.0f : -1.0f;
    }

    float GetDirection() const { return direction_; }

    void UpdateFacing(float deltaTime, float turnDuration) {
        const float targetAngle = direction_ > 0.0f ? 0.0f : kPi;
        float angleDelta = targetAngle - facingAngle_;
        while (angleDelta > kPi) angleDelta -= kPi * 2.0f;
        while (angleDelta < -kPi) angleDelta += kPi * 2.0f;
        const float blend = (std::min)(1.0f, deltaTime / turnDuration);
        facingAngle_ += angleDelta * blend;
    }

private:
    float direction_ = 1.0f;
    float facingAngle_ = 0.0f;
};

class WalkerBehavior final : public DirectionalEnemyBehavior {
public:
    using DirectionalEnemyBehavior::DirectionalEnemyBehavior;

    EnemyUpdateResult Update(const EnemyUpdateContext& context) override {
        EnemyUpdateResult result{};
        result.position = context.currentPosition;
        const float stepHeight = context.tileWorldSize * 0.65f;
        const float direction = GetDirection();
        const float centerY = result.position.y;
        const auto support = context.findStandingHeight(
            result.position.x, centerY - stepHeight, centerY + 0.06f);
        if (!support) {
            // 乗っていた床が消えたら、見えない足場に立ち続けない。
            fallSpeed_ += 18.0f * context.deltaTime;
            const float nextY = (std::max)(-8.0f, centerY - fallSpeed_ * context.deltaTime);
            const auto landing = context.findStandingHeight(result.position.x, nextY, centerY);
            result.position.y = landing.value_or(nextY);
            result.fellOutOfStage = !landing && nextY <= -8.0f;
            if (landing || result.fellOutOfStage) fallSpeed_ = 0.0f;
            return result;
        }

        fallSpeed_ = 0.0f;
        result.position.y = *support;
        const auto tryStep = [&](float travelDirection) -> std::optional<Vector3> {
            Vector3 candidate = result.position;
            candidate.x += travelDirection * context.tuning.walkerSpeed * context.deltaTime;
            const float aheadX = candidate.x + travelDirection * (context.halfExtents.x + 0.04f);
            const auto ahead = context.findStandingHeight(
                aheadX, *support - stepHeight, *support + stepHeight);
            if (!ahead) return std::nullopt;
            const auto underCenter = context.findStandingHeight(
                candidate.x, *support - stepHeight, *support + stepHeight);
            candidate.y = underCenter.value_or(*ahead);
            // 通常床と薄い床をまたいでいる間は、高い方に体を合わせる。
            const float footHalfWidth = (std::max)(0.0f, context.halfExtents.x - 0.01f);
            for (float footX : {candidate.x - footHalfWidth, candidate.x + footHalfWidth}) {
                if (const auto edge = context.findStandingHeight(
                        footX, *support - stepHeight, *support + stepHeight)) {
                    candidate.y = (std::max)(candidate.y, *edge);
                }
            }
            if (context.isBlocked(candidate, context.halfExtents.x, context.halfExtents.y)) {
                return std::nullopt;
            }
            return candidate;
        };
        if (const auto next = tryStep(direction)) {
            result.position = *next;
        } else if (const auto reverse = tryStep(-direction)) {
            // 両側とも進めないときは向きを保持し、毎フレーム反転しない。
            SetDirection(-direction);
            result.position = *reverse;
        }
        UpdateFacing(context.deltaTime, 0.20f);
        return result;
    }

private:
    float fallSpeed_ = 0.0f;
};

class FlyerBehavior final : public DirectionalEnemyBehavior {
public:
    using DirectionalEnemyBehavior::DirectionalEnemyBehavior;

    EnemyUpdateResult Update(const EnemyUpdateContext& context) override {
        EnemyUpdateResult result{};
        result.position = context.currentPosition;
        const float phase = static_cast<float>(context.placementIndex) * 0.73f;
        Vector3 candidate = context.spawnPosition;
        candidate.x += std::sin(context.runtimeTime * 1.25f + phase) * context.tuning.flyerHorizontalRange;
        candidate.y += std::sin(context.runtimeTime * 2.1f + phase) * context.tuning.flyerVerticalRange;
        if (!context.isBlocked(candidate, context.halfExtents.x, context.halfExtents.y)) {
            const float horizontalVelocity =
                std::cos(context.runtimeTime * 1.25f + phase) * (1.25f * context.tuning.flyerHorizontalRange);
            SetDirection(horizontalVelocity);
            result.position = candidate;
        }
        UpdateFacing(context.deltaTime, 0.24f);
        return result;
    }
};

class ChaserBehavior final : public EnemyBehavior {
public:
    EnemyUpdateResult Update(const EnemyUpdateContext& context) override {
        EnemyUpdateResult result{};
        result.position = context.currentPosition;
        const float detectDistance = context.tuning.chaserDetectDistance;
        const float loseDistance = context.tuning.chaserLoseDistance;
        const float playerDx = context.playerPosition.x - result.position.x;
        const float playerDy = context.playerPosition.y - result.position.y;
        const float playerDistance = std::sqrt(playerDx * playerDx + playerDy * playerDy);
        if (!alerted_ && playerDistance <= detectDistance) {
            alerted_ = true;
            result.alertStarted = true;
        } else if (alerted_ && playerDistance >= loseDistance) {
            alerted_ = false;
        }

        const Vector3 target = alerted_ ? context.playerPosition : context.spawnPosition;
        const float dx = target.x - result.position.x;
        const float dy = target.y - result.position.y;
        const float distance = std::sqrt(dx * dx + dy * dy);
        if (distance > 0.02f) {
            const float moveDistance = (alerted_ ? context.tuning.chaserPursuitSpeed
                : context.tuning.chaserReturnSpeed) * context.deltaTime;
            const float step = (std::min)(moveDistance, distance) / distance;
            Vector3 candidate = result.position;
            candidate.x += dx * step;
            if (!context.isBlocked(candidate, context.halfExtents.x, context.halfExtents.y)) {
                result.position.x = candidate.x;
            }
            candidate = result.position;
            candidate.y += dy * step;
            if (!context.isBlocked(candidate, context.halfExtents.x, context.halfExtents.y)) {
                result.position.y = candidate.y;
            }
        }
        result.hasColorOverride = true;
        result.color = alerted_ ? Vector4{1.0f, 0.9f, 0.1f, 1.0f}
                                : Vector4{0.95f, 0.12f, 0.12f, 1.0f};
        return result;
    }

private:
    bool alerted_ = false;
};
}

std::unique_ptr<EnemyBehavior> CreateEnemyBehavior(int itemId, float initialDirection) {
    switch (itemId) {
    case 22:
        return std::make_unique<WalkerBehavior>(initialDirection);
    case 23:
        return std::make_unique<FlyerBehavior>(initialDirection);
    case 24:
        return std::make_unique<ChaserBehavior>();
    default:
        return nullptr;
    }
}
