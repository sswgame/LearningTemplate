/**
 * @file ArenaEnemyAIComponent.h
 * @brief 적 유닛의 AI 조종자 — 감각(대상 · 거리)만 냅니다. 판단은 행동 트리 데이터(`data/ai/grunt.bt.xml` · `caster.bt.xml`)이고, 폰(`ArenaUnitComponent`)과 따로 살며 의도만 냅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ArenaGameModeComponent;
    class GameObjectHandle;

    /**
     * @class ArenaEnemyAIComponent
     * @brief 디렉터가 적 유닛을 세울 때 그 종류의 AI 프리팹(`gruntai` · `casterai` — 트리만 다르다)으로 함께 세워 빙의시킵니다. 대상은 디렉터의 유닛 모습에서 가장 가까운 적대 유닛입니다.
     * @details 감각은 조종 시스템이 틱 전에 게임 스레드에서 부릅니다(`updateBlackboard`) — 대상의 자리는 그 메시의 지금 월드 자리(이번 프레임 시작)를 읽습니다.
     *          블랙보드: `SelfPosition` · `TargetPosition`(위치) · `TargetDistance`(m). 자기 자리를 모르면 셋 다, 대상이 없으면 대상 둘을 지웁니다.
     *          판단 상태(`ai.state`, 감시 값 `AI.State`)는 트리가 정한다: 근접은 `Idle` · `Chase` · `Strike`, 원거리는 `Idle` · `Chase` · `Retreat` · `Hold` 다.
     *          바라보기는 대상을 초점으로(`ai.focus`) — 적 유닛은 조종 요를 바라본다(`PawnFacingMode::ControlYaw`), 물러나도 대상을 본다.
     */
    REFLECT( Category = "AbilityArena", DisplayName = "Arena Enemy AI", Tooltip = "Arena enemy AI controller: senses the nearest hostile; its behavior tree decides" )
    class SW_KIT_API ArenaEnemyAIComponent : public AIControllerComponent
    {
    public:
        REFLECT_BODY();

        static constexpr BlackboardKey<float3>  kSelfPositionKey{ "SelfPosition" };
        static constexpr BlackboardKey<float3>  kTargetPositionKey{ "TargetPosition" };
        static constexpr BlackboardKey<float32> kTargetDistanceKey{ "TargetDistance" };

        explicit ArenaEnemyAIComponent( GameObject& owner );
        ~ArenaEnemyAIComponent() override = default;

        /**
         * @brief 유닛 @p self 의 자리(`SelfPosition`)와 가장 가까운 적대 유닛의 자리 · 거리(`TargetPosition` · `TargetDistance`)를 @p blackboard 에 적습니다. 대상이 없으면 대상 두 값을 지웁니다.
         * @return 자기 자리를 찾았으면 true 입니다. 못 찾으면 아무것도 적지 않습니다. 자동 전투 AI(`ArenaAutoBattleAIComponent`)도 같은 감각을 이것으로 적는다.
         */
        static bool writeTargetSense( Blackboard& blackboard, const ArenaGameModeComponent& gameMode, GameObjectHandle self );
        /** @brief 대상 자리 · 거리 키를 지웁니다(감각이 대상을 못 정한 틱). */
        static void clearTargetSense( Blackboard& blackboard );

    protected:
        void updateBlackboard( const ControlFrameContext& context, const PawnComponent& pawn ) override;
    };
} // namespace sw
