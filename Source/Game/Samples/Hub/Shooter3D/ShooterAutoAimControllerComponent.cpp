#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/Radians.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/LockOnSelector.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterAutoPlayParams.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ShooterAutoAimControllerComponent
     * @brief 자동 플레이가 켜지면 디렉터가 `prefabs/autoplay_ai.prefab.xml` 로 세워 플레이어 폰에 빙의시킵니다(`gv_hubAutoPlay` · 에디터 툴바 스위치 하나 — 끄면 플레이어 조종자가 다시 쥔다).
     * @details 몸(`ShooterPlayerComponent`)에는 자동 플레이 분기가 없습니다 — 트리가 사람과 같은 의도(이동 · 조종 회전 · `Fire` · `Melee` · `Weapon1` · `Weapon2`)를 냅니다.
     *          감각은 블랙보드에 사실과 문턱을 적습니다: `CirclePoint`(아레나 가운데를 도는 나선(접선 + 안쪽)의 앞 점, 판이 아니거나 플레이어가 쓰러졌으면 지운다) · `HasEnemy` ·
     *          `AimPoint`(보이는 적 가운데 가장 가까운 가슴, 보이는 적이 없으면 가장 가까운 가슴) · `TargetVisible` · `TargetDistance` · `AimError`(조준 요 오차의 크기) ·
     *          `WeaponIndex` · `RifleAmmo` · `ShotgunAmmo` 와 칸의 `AimTolerance` · `EngageDistance` · `CloseRangeDistance` · `MeleeReach` · `Melee` · `MeleeOnly`(근접 강제, 쏘지 않는다).
     *          조종 회전은 `_turnRate` 로 돈다. 표적이 바뀌어도 시점이 튀지 않게. 적 목록 · 상자는 디렉터가 앞 프레임에 적은 것을 읽습니다(조종 단계 — 틱 전, 게임 스레드).
     *          언리얼 `AAIController` + BT 서비스(감각) + 트리(판단)와 같은 나눔이다 — 스켈레톤 적(`ShooterEnemyAIControllerComponent`)과 같은 모양.
     */
    REFLECT( Category = "Shooter", DisplayName = "Shooter Auto Aim Controller", Tooltip = "AI controller that aims, shoots, picks weapons and circles the arena with the player pawn when auto play is on" )
    class ShooterAutoAimControllerComponent : public AIControllerComponent
    {
    public:
        REFLECT_BODY();

        explicit ShooterAutoAimControllerComponent( GameObject& owner );
        ~ShooterAutoAimControllerComponent() override = default;

    protected:
        void updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn ) override;

    private:
        PROPERTY( Category = "Auto Play", DisplayName = "Engage Distance", Tooltip = "Shoots at enemies inside this distance", Min = 0.0, Units = m )
        float32 _engageDistance{ 7.0f };
        PROPERTY( Category = "Auto Play", DisplayName = "Close Range Distance", Tooltip = "Inside this distance the shotgun, outside it the rifle", Min = 0.0, Units = m )
        float32 _closeRangeDistance{ 8.0f };
        PROPERTY( Category = "Auto Play", DisplayName = "Aim Tolerance", Tooltip = "Fires when the aim is off by less than this (blackboard AimTolerance, radians)", Min = 0.0 )
        Radians _aimTolerance{ Radians::fromDegrees( 3.0f ) };
        PROPERTY( Category = "Auto Play", DisplayName = "Circle Tangent", Tooltip = "Sideways part of the circling move, multiplied by the position", Min = 0.0 )
        float32 _circleTangent{ 0.08f };
        PROPERTY( Category = "Auto Play", DisplayName = "Circle Inward", Tooltip = "Part of the circling move that pulls toward the centre, multiplied by the position", Min = 0.0 )
        float32 _circleInward{ 0.04f };
        PROPERTY( Category = "Auto Play", DisplayName = "Melee", Tooltip = "Also presses Melee when a visible enemy is inside the player's melee reach" )
        uint8 _bMelee : 1;
    };

    namespace
    {
        struct ShooterAutoAimControllerComponentInternal
        {
            static constexpr float32 kAutoAimTurnRate = 3.0f;

            static constexpr BlackboardKey<float3>  kCirclePointKey{ "CirclePoint" };
            static constexpr BlackboardKey<bool>    kHasEnemyKey{ "HasEnemy" };
            static constexpr BlackboardKey<float3>  kAimPointKey{ "AimPoint" };
            static constexpr BlackboardKey<bool>    kTargetVisibleKey{ "TargetVisible" };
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
        setTurnRate( ShooterAutoAimControllerComponentInternal::kAutoAimTurnRate );
        requireBehaviorTree();
        using Internal = ShooterAutoAimControllerComponentInternal;
        getBlackboard().declare( Internal::kCirclePointKey, Internal::kHasEnemyKey, Internal::kAimPointKey, Internal::kTargetVisibleKey, kTargetDistanceKey,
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
        pGameMode->collectAimCandidates( eye, listCandidate );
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
        blackboard.set( kTargetDistanceKey, bestDistance );
        blackboard.set( Internal::kAimErrorKey, MathUtil::abs( MathUtil::wrapAngle( targetYaw - getControlYaw() ) ) );
        blackboard.set( Internal::kAimToleranceKey, _aimTolerance.radians() );
        blackboard.set( Internal::kEngageDistanceKey, _engageDistance );
        blackboard.set( Internal::kMeleeReachKey, pPlayer->getMeleeReach() );
        // 근접 강제는 쏘지 않는다. 쏘면 적이 닿는 거리까지 살아 오는지가 교전 결과에 달려 근접이 날지가 판마다 갈렸다.
        // 쏘지 않으면 적은 제 공격 자리(멈춤 거리 1.45 m)까지 오고, 그 자리는 근접 거리(2.2 m) 안이라 휘두름이 반드시 난다.
        const ShooterAutoPlayParams* const pParams      = GameInstanceSubsystem::findSubsystem<ShooterAutoPlayParams>();
        const bool                         bMeleeForced = pParams != nullptr && pParams->isMeleeForced();
        const bool                         bRifleForced = pParams != nullptr && pParams->isRifleForced();
        blackboard.set( Internal::kCloseRangeDistanceKey, bRifleForced ? 0.0f : _closeRangeDistance );
        blackboard.set( Internal::kMeleeKey, _bMelee == SW_TRUE || bMeleeForced );
        blackboard.set( Internal::kMeleeOnlyKey, bMeleeForced );
        // 무기: 0 소총 · 1 산탄총. 탄은 탄창 + 예비 — 트리가 남은 쪽만 고른다.
        const WeaponState& rifle   = pPlayer->getWeapon( 0 );
        const WeaponState& shotgun = pPlayer->getWeapon( 1 );
        blackboard.set( Internal::kWeaponIndexKey, pPlayer->getWeaponIndex() );
        blackboard.set( Internal::kRifleAmmoKey, rifle.getMagazineAmmo() + rifle.getReserveAmmo() );
        blackboard.set( Internal::kShotgunAmmoKey, shotgun.getMagazineAmmo() + shotgun.getReserveAmmo() );
    }
} // namespace sw

#include "ShooterAutoAimControllerComponent.cpp.gen.inl"
