/**
 * @file VoxelAutoPlayControllerComponent.cpp
 * @brief 복셀 키트의 자동 플레이를 맡는 AI 조종자의 감각입니다. 판단(걷기 · 막히면 점프 · 부수기 · 놓기)은 행동 트리 데이터(프리팹의 `_behaviorTree`)입니다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/Radians.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelGameModeComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/Component/VoxelPlayerComponent.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class VoxelAutoPlayControllerComponent
     * @brief 자동 플레이가 켜지면 디렉터가 `_autoPlayPrefab` 으로 스폰해서 플레이어 폰에 빙의시키는 조종자입니다.
     *        게임의 자동 플레이 변수(`SW_GAME_AUTOPLAY`)와 에디터 툴바의 스위치가 같은 스위치를 켜고 끕니다. 끄면 플레이어 조종자가 폰을 다시 가져갑니다.
     * @details 몸(`VoxelPlayerComponent`)에는 자동 플레이용 분기가 없습니다. 트리가 플레이어와 같은 의도(이동, 조종 회전, `Voxel.Jump`, `Voxel.Break`, `Voxel.Place`)를 냅니다.
     *          감각은 한 주기(기본 12초)의 시계와 걷는 길을 블랙보드에 적습니다 — 주기 동안 앞으로 걸으며 천천히 돌고(앞 절반은 오른쪽, 뒤 절반은 왼쪽) 아래를 조금 본다.
     *          적는 것: `Playing` · `FocusPoint` · `WalkTarget` · `Blocked`(앞 블록이 막았다 — 월드는 이것을 위해서만 읽는다) · `InWater` · `CycleTime` · `PreviousCycleTime`,
     *          칸의 `BreakStart` · `BreakEnd` · `PlaceAt`. 판단 상태(감시 값 `AI.State`)는 트리가 정한다: `Walk`, `Break`, `Place`.
     *          언리얼 `AAIController` + BT 서비스(감각) + 트리(판단)와 같은 나눔이다.
     */
    REFLECT( Category = "Voxel", DisplayName = "Voxel Auto Play Controller", Tooltip = "AI controller that walks, breaks and places blocks with the player pawn when auto play is on" )
    class VoxelAutoPlayControllerComponent : public AIControllerComponent
    {
    public:
        REFLECT_BODY();

        explicit VoxelAutoPlayControllerComponent( GameObject& owner );
        ~VoxelAutoPlayControllerComponent() override = default;

    protected:
        void updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn ) override;

    private:
        PROPERTY( Category = "Auto Play", DisplayName = "Cycle Seconds", Tooltip = "Length of one walk, break and place cycle", Min = 0.1, Units = s )
        Duration _cycle{ Duration::fromSeconds( 12 ) };
        PROPERTY( Category = "Auto Play", DisplayName = "Turn Right Rate", Tooltip = "Yaw speed in the first half of the cycle", Units = "rad/s" )
        float32 _turnRightRate{ 0.25f };
        PROPERTY( Category = "Auto Play", DisplayName = "Turn Left Rate", Tooltip = "Yaw speed in the second half of the cycle", Units = "rad/s" )
        float32 _turnLeftRate{ -0.15f };
        PROPERTY( Category = "Auto Play", DisplayName = "Look Down Pitch", Tooltip = "Pitch held while walking (negative looks down)" )
        Radians _lookDownPitch{ Radians::fromRadians( -0.35f ) };
        PROPERTY( Category = "Auto Play", DisplayName = "Break Start", Tooltip = "Time in the cycle at which Break is held", Min = 0.0, Units = s )
        float32 _breakStart{ 3.0f };
        PROPERTY( Category = "Auto Play", DisplayName = "Break End", Tooltip = "Time in the cycle at which Break is released", Min = 0.0, Units = s )
        float32 _breakEnd{ 6.5f };
        PROPERTY( Category = "Auto Play", DisplayName = "Place At", Tooltip = "Time in the cycle at which one block is placed", Min = 0.0, Units = s )
        float32 _placeAt{ 9.0f };
        PROPERTY( Category = "Auto Play", DisplayName = "Focus Distance", Tooltip = "Distance to the point looked at (turns the control rotation toward it)", Min = 0.0, Units = m )
        float32 _focusDistance{ 10.0f };
        PROPERTY( Category = "Auto Play", DisplayName = "Walk Look Ahead", Tooltip = "Distance to the walk target, set again ahead every tick", Min = 0.0, Units = m )
        float32 _walkLookAhead{ 4.0f };
        PROPERTY( Category = "Auto Play", DisplayName = "Block Look Ahead", Tooltip = "Distance ahead checked for a blocking block", Min = 0.0, Units = m )
        float32 _blockLookAhead{ 0.6f };

        PROPERTY( NoSave )
        float32 _timer; ///< 행동 주기를 측정하는 시간(감각이 판이 도는 판단마다 더한다)
    };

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

#include "VoxelAutoPlayControllerComponent.cpp.gen.inl"
