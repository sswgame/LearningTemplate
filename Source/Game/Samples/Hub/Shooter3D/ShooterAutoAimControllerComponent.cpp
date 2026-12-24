#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterAutoAimControllerComponent.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/Ray.h"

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

            /**
             * @brief 눈에서 점까지 막는 상자가 없으면 true 입니다(시야). 상자는 디렉터가 모은 막는 상자 — 그 상자로 정적 강체를 만들므로 물리 질의와 같은 벽이다.
             * @details 생각은 틱(워커)에서 돌아 물리 씬을 묻지 않는다(물리 씬은 게임 스레드만). 같은 상자 목록을 기하로 본다.
             */
            static bool isVisible( const float3& eye, const float3& point, const vector<ShooterArenaBox>& listBox )
            {
                const float3  toPoint  = point - eye;
                const float32 distance = toPoint.getLength();
                if ( distance <= MathUtil::kLooseEpsilon )
                    return true;
                Ray ray;
                ray._origin    = eye;
                ray._direction = toPoint * ( 1.0f / distance );
                for ( const ShooterArenaBox& box : listBox )
                {
                    float32 hitDistance = 0.0f;
                    float3  normal{};
                    if ( box.intersectRay( ray, distance, hitDistance, normal ) && hitDistance < distance )
                        return false;
                }
                return true;
            }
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
        const float3                    eye      = origin.toAbsolute( pPlayer->getEyePosition() );
        const vector<ShooterEnemyView>& listView = pGameMode->getEnemyViews();
        const ShooterEnemyView*         pView    = listView.data();
        vector<LockOnCandidate>         listCandidate;
        listCandidate.reserve( listView.size() );
        for ( size_t viewIndex = 0; viewIndex < listView.size(); ++viewIndex )
        {
            const float3 chest    = pView[viewIndex].computeAimPoint( _chestHeight );
            const bool   bVisible = Internal::isVisible( eye, chest, pGameMode->getBoxes() );
            listCandidate.push_back( LockOnCandidate{ chest, static_cast<uint64>( viewIndex ) + 1u, 0.0f, bVisible ? SW_TRUE : SW_FALSE } );
        }
        const uint64 bestID = LockOnSelector::findBest( LockOnRules::makeNearest( Internal::kSearchRadius ), eye, float3{ 0.0f, 0.0f, 1.0f }, listCandidate );
        blackboard.set( Internal::kHasEnemyKey, bestID != 0 );
        if ( bestID == 0 )
            return;
        const LockOnCandidate& best         = listCandidate[static_cast<size_t>( bestID - 1u )];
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
        blackboard.set( Internal::kCloseRangeDistanceKey, _closeRangeDistance );
        blackboard.set( Internal::kMeleeReachKey, pPlayer->getMeleeReach() );
        // 근접 강제는 쏘지 않는다. 쏘면 적이 닿는 거리까지 살아 오는지가 교전 결과에 달려 근접이 날지가 판마다 갈렸다.
        // 쏘지 않으면 적은 제 공격 자리(멈춤 거리 1.45 m)까지 오고, 그 자리는 근접 거리(2.2 m) 안이라 휘두름이 반드시 난다.
        const ShooterAutoPlayParams* const pParams      = game::findSubsystem<ShooterAutoPlayParams>();
        const bool                         bMeleeForced = pParams != nullptr && pParams->isMeleeForced();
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
