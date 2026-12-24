#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterAutoAimControllerComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/LockOnSelector.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

namespace sw
{
    namespace
    {
        struct ShooterAutoAimControllerComponentInternal
        {
            static constexpr BlackboardKey<float3>  kCirclePointKey{ "CirclePoint" };
            static constexpr BlackboardKey<bool>    kHasEnemyKey{ "HasEnemy" };
            static constexpr BlackboardKey<float3>  kAimPointKey{ "AimPoint" };
            static constexpr BlackboardKey<bool>    kTargetVisibleKey{ "TargetVisible" };
            static constexpr BlackboardKey<float32> kTargetDistanceKey{ "TargetDistance" };
            static constexpr BlackboardKey<float32> kAimErrorKey{ "AimError" };
            static constexpr BlackboardKey<float32> kAimToleranceKey{ "AimTolerance" };
            static constexpr BlackboardKey<float32> kEngageDistanceKey{ "EngageDistance" };
            static constexpr BlackboardKey<float32> kCloseRangeDistanceKey{ "CloseRangeDistance" };
            static constexpr BlackboardKey<float32> kMeleeReachKey{ "MeleeReach" };
            static constexpr BlackboardKey<bool>    kMeleeKey{ "Melee" };
            static constexpr BlackboardKey<bool>    kMeleeOnlyKey{ "MeleeOnly" };
            static constexpr BlackboardKey<int32>   kWeaponIndexKey{ "WeaponIndex" };
            static constexpr BlackboardKey<int32>   kRifleAmmoKey{ "RifleAmmo" };
            static constexpr BlackboardKey<int32>   kShotgunAmmoKey{ "ShotgunAmmo" };
            /** @brief 겨눌 적을 찾는 거리(m)입니다. 아레나보다 커서 모든 적이 후보다. */
            static constexpr float32 kSearchRadius = 1000.0f;
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool ShooterAutoPlayParams::isEnemiesOff() const
    {
        return _pEnemiesOff != nullptr && static_cast<int32>( *_pEnemiesOff ) != 0;
    }

    bool ShooterAutoPlayParams::isMeleeForced() const
    {
        return _pForceMelee != nullptr && static_cast<int32>( *_pForceMelee ) != 0;
    }

    bool ShooterAutoPlayParams::isRifleForced() const
    {
        return _pForceRifle != nullptr && static_cast<int32>( *_pForceRifle ) != 0;
    }

    ShooterAutoAimControllerComponent::ShooterAutoAimControllerComponent( GameObject& owner )
        : AIControllerComponent{ owner }
        , _bMelee{ SW_FALSE }
    {
        // 사람처럼 돈다 — 표적이 바뀔 때 한 프레임에 수십 도 돌면 3인칭 몸 · 카메라가 튄다.
        setTurnRate( 3.0f );
        requireBehaviorTree();
        using Internal = ShooterAutoAimControllerComponentInternal;
        getBlackboard().declare( Internal::kCirclePointKey, Internal::kHasEnemyKey, Internal::kAimPointKey, Internal::kTargetVisibleKey, Internal::kTargetDistanceKey,
                                 Internal::kAimErrorKey, Internal::kAimToleranceKey, Internal::kEngageDistanceKey, Internal::kCloseRangeDistanceKey, Internal::kMeleeReachKey,
                                 Internal::kMeleeKey, Internal::kMeleeOnlyKey, Internal::kWeaponIndexKey, Internal::kRifleAmmoKey, Internal::kShotgunAmmoKey );
    }

    void ShooterAutoAimControllerComponent::updateBlackboard( const ControlFrameContext& /*context*/, const PawnComponent& pawn )
    {
        using Internal                             = ShooterAutoAimControllerComponentInternal;
        Blackboard&                     blackboard = getBlackboard();
        const GameObjectManager*        pManager   = pawn.findManager();
        const ShooterPlayerComponent*   pPlayer    = pawn.getOwner().getComponent<ShooterPlayerComponent>();
        const ShooterGameModeComponent* pGameMode =
            pManager != nullptr && pPlayer != nullptr ? GameModeComponent::resolve<ShooterGameModeComponent>( *pManager, pPlayer->getGameMode() ) : nullptr;
        if ( pGameMode == nullptr || pPlayer->isAlive() == false )
        {
            blackboard.clearValue( Internal::kCirclePointKey ); // 트리가 서고 초점을 지운다
            return;
        }

        // 아레나 가운데를 도는 나선 — 접선으로 돌고 안쪽으로 조금 끈다. 가운데 가까이에서는 그 점이 도착 거리 안이라 선다.
        const WorldOrigin& origin = pManager->getWorldOrigin(); // 시뮬레이션은 절대, 블랙보드(이동 · 시선)는 씬 자리다
        const float3       feet   = pPlayer->getFeetPosition()._value;
        const float3       circle = float3{ -feet._z * _circleTangent - feet._x * _circleInward, 0.0f, feet._x * _circleTangent - feet._z * _circleInward };
        blackboard.set( Internal::kCirclePointKey, origin.toLocal( float3{ feet._x + circle._x, 0.0f, feet._z + circle._z } ) );

        // 보이는 적 가운데 가장 가까운 가슴. 보이는 적이 없으면 가장 가까운 적을 겨누되 쏘지 않는다(엄폐물에 탄을 버리지 않는다 — 트리가 TargetVisible 을 본다).
        const float3            eye = origin.toAbsolute( pPlayer->getEyePosition() );
        vector<LockOnCandidate> listCandidate;
        pGameMode->collectAimCandidates( eye, _chestHeight, listCandidate );
        const uint64 bestID = LockOnSelector::findBest( LockOnRules::makeNearest( Internal::kSearchRadius ), eye, float3{ 0.0f, 0.0f, 1.0f }, listCandidate );
        blackboard.set( Internal::kHasEnemyKey, bestID != 0 );
        if ( bestID == 0 )
            return;
        const LockOnCandidate& best         = *VectorUtil::findBy<&LockOnCandidate::_id>( listCandidate, bestID );
        const float3           aimPoint     = best._position;
        const bool             bVisible     = best._bVisible == SW_TRUE;
        const float32          bestDistance = float3::getDistance( eye, aimPoint );

        const float3  toTarget  = aimPoint - eye;
        const float32 targetYaw = OrientationUtil::computeYaw( toTarget );
        blackboard.set( Internal::kAimPointKey, origin.toLocal( aimPoint ) );
        blackboard.set( Internal::kTargetVisibleKey, bVisible );
        blackboard.set( Internal::kTargetDistanceKey, bestDistance );
        blackboard.set( Internal::kAimErrorKey, MathUtil::abs( MathUtil::wrapAngle( targetYaw - getControlYaw() ) ) );
        blackboard.set( Internal::kAimToleranceKey, _aimTolerance.radians() );
        blackboard.set( Internal::kEngageDistanceKey, _engageDistance );
        blackboard.set( Internal::kMeleeReachKey, pPlayer->getMeleeReach() );
        // 근접 강제는 쏘지 않는다. 쏘면 적이 닿는 거리까지 살아 오는지가 교전 결과에 달려 근접이 날지가 판마다 갈렸다.
        // 쏘지 않으면 적은 제 공격 자리(멈춤 거리 1.45 m)까지 오고, 그 자리는 근접 거리(2.2 m) 안이라 휘두름이 반드시 난다.
        const ShooterAutoPlayParams* const pParams      = game::findSubsystem<ShooterAutoPlayParams>();
        const bool                         bMeleeForced = pParams != nullptr && pParams->isMeleeForced();
        const bool                         bRifleForced = pParams != nullptr && pParams->isRifleForced();
        blackboard.set( Internal::kCloseRangeDistanceKey, bRifleForced ? 0.0f : _closeRangeDistance );
        blackboard.set( Internal::kMeleeKey, _bMelee == SW_TRUE || bMeleeForced );
        blackboard.set( Internal::kMeleeOnlyKey, bMeleeForced );
        // 무기: 0 소총 · 1 산탄총. 탄은 탄창 + 예비 — 트리가 남은 쪽만 고른다.
        const WeaponState& rifle   = pPlayer->getWeapon( 0 );
        const WeaponState& shotgun = pPlayer->getWeapon( 1 );
        blackboard.set( Internal::kWeaponIndexKey, static_cast<int32>( pPlayer->getWeaponIndex() ) );
        blackboard.set( Internal::kRifleAmmoKey, static_cast<int32>( rifle.getMagazineAmmo() + rifle.getReserveAmmo() ) );
        blackboard.set( Internal::kShotgunAmmoKey, static_cast<int32>( shotgun.getMagazineAmmo() + shotgun.getReserveAmmo() ) );
    }
} // namespace sw
