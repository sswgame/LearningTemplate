#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelAutoPlayControllerComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelPlayerComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    namespace
    {
        struct VoxelAutoPlayControllerComponentInternal
        {
            static constexpr float32 kMaxStepTime = 0.1f; ///< 긴 프레임을 자른다

            static constexpr BlackboardKey<bool>    kPlayingKey{ "Playing" };
            static constexpr BlackboardKey<float3>  kFocusPointKey{ "FocusPoint" };
            static constexpr BlackboardKey<float3>  kWalkTargetKey{ "WalkTarget" };
            static constexpr BlackboardKey<bool>    kBlockedKey{ "Blocked" };
            static constexpr BlackboardKey<bool>    kInWaterKey{ "InWater" };
            static constexpr BlackboardKey<float32> kCycleTimeKey{ "CycleTime" };
            static constexpr BlackboardKey<float32> kPreviousCycleTimeKey{ "PreviousCycleTime" };
            static constexpr BlackboardKey<float32> kBreakStartKey{ "BreakStart" };
            static constexpr BlackboardKey<float32> kBreakEndKey{ "BreakEnd" };
            static constexpr BlackboardKey<float32> kPlaceAtKey{ "PlaceAt" };
        };
    } // namespace

    VoxelAutoPlayControllerComponent::VoxelAutoPlayControllerComponent( GameObject& owner )
        : AIControllerComponent{ owner }
        , _timer{ 0.0f }
    {
        using Internal = VoxelAutoPlayControllerComponentInternal;
        requireBehaviorTree();
        getBlackboard().declare( Internal::kPlayingKey, Internal::kFocusPointKey, Internal::kWalkTargetKey, Internal::kBlockedKey, Internal::kInWaterKey, Internal::kCycleTimeKey,
                                 Internal::kPreviousCycleTimeKey, Internal::kBreakStartKey, Internal::kBreakEndKey, Internal::kPlaceAtKey );
    }

    void VoxelAutoPlayControllerComponent::updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn )
    {
        using Internal                           = VoxelAutoPlayControllerComponentInternal;
        Blackboard&                   blackboard = getBlackboard();
        const GameObjectManager*      pManager   = pawn.findManager();
        const VoxelPlayerComponent*   pPlayer    = pawn.getOwner().getComponent<VoxelPlayerComponent>();
        const VoxelGameModeComponent* pGameMode =
            pManager != nullptr && pPlayer != nullptr ? GameModeComponent::resolve<VoxelGameModeComponent>( *pManager, pPlayer->getGameMode() ) : nullptr;
        const bool bPlaying = pGameMode != nullptr && pGameMode->isStarted() && context._deltaTime.count() > 0.0f;
        blackboard.set( Internal::kPlayingKey, bPlaying );
        if ( bPlaying == false )
            return; // 트리가 아무것도 바꾸지 않는다 — 시계도 서 있다
        const float32 deltaTime     = MathUtil::min( context._deltaTime.count(), VoxelAutoPlayControllerComponentInternal::kMaxStepTime );
        const float32 cycleSeconds  = _cycle.toSecondsFloat32(); // `_timer` 누적기와 같은 float 로 나눈다
        const float32 previousCycle = MathUtil::fmod( _timer, cycleSeconds );
        _timer += deltaTime;
        const float32 cycle = MathUtil::fmod( _timer, cycleSeconds );

        // 바라보기: 요(yaw)는 천천히 돌고 피치는 아래를 조금 봅니다. 그 방향의 점을 초점으로 두면 베이스 클래스가 조종 회전을 돌립니다.
        const float32 yaw   = getControlYaw() + deltaTime * ( cycle < cycleSeconds * 0.5f ? _turnRightRate : _turnLeftRate );
        const float32 pitch = _lookDownPitch.radians();
        const float3  flat  = OrientationUtil::computeLookDirection( yaw, 0.0f );
        const float3  look  = OrientationUtil::computeLookDirection( yaw, pitch );
        const float3  eye   = pPlayer->getBody().getEyePosition();
        const float3  feet  = pPlayer->getBody().getPosition();
        blackboard.set( Internal::kFocusPointKey, eye + look * _focusDistance );
        blackboard.set( Internal::kWalkTargetKey, feet + flat * _walkLookAhead );

        // 앞이 막혔는지(물에서는 트리가 위로 헤엄친다).
        const VoxelWorld& world = pGameMode->getWorld();
        const float3      ahead = feet + flat * _blockLookAhead;
        blackboard.set( Internal::kBlockedKey, world.isSolid( GridTopology::floorToCoordinate( ahead._x ), GridTopology::floorToCoordinate( feet._y + 0.5f ),
                                                              GridTopology::floorToCoordinate( ahead._z ) ) );
        blackboard.set( Internal::kInWaterKey, pPlayer->getBody().isInWater() );
        // 주기 시계와 구간 — 놓기는 PlaceAt 을 지나는 판단 한 번이라 지난 시각도 적는다.
        blackboard.set( Internal::kCycleTimeKey, cycle );
        blackboard.set( Internal::kPreviousCycleTimeKey, previousCycle );
        blackboard.set( Internal::kBreakStartKey, _breakStart );
        blackboard.set( Internal::kBreakEndKey, _breakEnd );
        blackboard.set( Internal::kPlaceAtKey, _placeAt );
    }
} // namespace sw
