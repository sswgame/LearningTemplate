/**
 * @file VoxelAutoPlayControllerComponent.h
 * @brief 복셀 키트의 자동 플레이를 맡는 AI 조종자의 감각입니다. 판단(걷기 · 막히면 점프 · 부수기 · 놓기)은 행동 트리 데이터(프리팹의 `_behaviorTree`)입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Radians.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"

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
    class SW_KIT_API VoxelAutoPlayControllerComponent : public AIControllerComponent
    {
    public:
        REFLECT_BODY();

        VoxelAutoPlayControllerComponent();
        ~VoxelAutoPlayControllerComponent() override = default;

    protected:
        void updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn ) override;

    private:
        PROPERTY( Category = "Auto Play", DisplayName = "Cycle Seconds", Tooltip = "Length of one walk, break and place cycle", Min = 0.1, Units = s )
        Duration _cycleSeconds{ Duration::fromSeconds( 12 ) };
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

        PROPERTY( Transient )
        float32 _timer; ///< 행동 주기를 측정하는 시간(감각이 판이 도는 판단마다 더한다)
    };
} // namespace sw
