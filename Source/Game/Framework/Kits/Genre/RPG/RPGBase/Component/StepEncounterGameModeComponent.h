/**
 * @file StepEncounterGameModeComponent.h
 * @brief 걷다가 걸음마다 조우를 굴려 전투를 여는 RPG 디렉터의 베이스입니다(JRPG · 몬스터 수집).
 * @details 걸음 세기 · 쉼터 · 연 전투 수와 전투마다의 난수 시드 · 조우와 휴식의 소리를 쥔다. 조우 표와 전투 규칙은 키트마다 달라 파생에 남는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/RateAccumulator.h"

#include "Engine/Base/WorldOrigin.h"

#include "Game/Framework/Kits/Genre/RPG/RPGBase/Component/GroundWalkGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class StepEncounterGameModeComponent
     * @brief 걷기(걸음 조우) ↔ 전투를 오가는 판의 걷기 몫입니다.
     */
    REFLECT( Abstract, Category = "RPG", DisplayName = "Step Encounter Game Mode", Tooltip = "Base of the game modes that walk, roll an encounter per step and open battles" )
    class SW_KIT_BASE_API StepEncounterGameModeComponent : public GroundWalkGameModeComponent
    {
    public:
        REFLECT_BODY();

        ~StepEncounterGameModeComponent() override;

        AbsolutePosition getRestPosition() const { return AbsolutePosition::fromGround( _restPosition ); }
        /** @brief 쉼터를 쓸 수 있는 거리 안이면 true 입니다. */
        bool isNearRest() const { return isNear( _restPosition ); }

    protected:
        explicit StepEncounterGameModeComponent( GameObject& owner );

        /** @brief 플레이어가 @p target 에서 쓰는 거리(`_useRadius`) 안이면 true 입니다. */
        [[nodiscard]] bool isNear( const float2& target ) const;
        /** @brief 플레이어를 @p ground 에 세우고 걸음 몫을 처음부터 셉니다. */
        void placeWalker( const float2& ground );
        /** @brief @p deltaTime 초 걷고 이번에 찬 걸음 수를 냅니다. 부르는 쪽이 걸음마다 조우를 굴린다. */
        [[nodiscard]] int32 walkSteps( float32 deltaTime );
        /** @brief 걸음을 멈추고 전투 수를 셉니다. @return 이 전투의 난수 시드입니다(저장을 거쳐도 같은 전투가 나온다). */
        [[nodiscard]] uint32 takeBattleSeed();
        int32                getBattleCount() const { return _battleCount; }
        void                 queueEncounterSound();
        void                 queueRestSound();

    private:
        PROPERTY( Category = "Field", DisplayName = "Rest", Tooltip = "Absolute ground-plane position (X, Z) of the inn or camp" )
        float2 _restPosition{ 0.0f, 2.0f };
        PROPERTY( Category = "Field", DisplayName = "Use Radius", Tooltip = "Distance at which the rest place and the other places of the field react", Min = 0.1, Units = m, Meta = "Shape=None" )
        float32 _useRadius{ 1.0f };
        PROPERTY( Category = "Field", DisplayName = "Step Length", Tooltip = "Distance walked per encounter step", Min = 0.1, Units = m )
        float32 _stepLength{ 1.0f };
        PROPERTY( Required, Category = "Sound", DisplayName = "Encounter Sound" )
        hashed_string _encounterSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Rest Sound" )
        hashed_string _restSound;

        PROPERTY( RuntimeState )
        RateAccumulator _stride{}; ///< 다음 걸음까지 걸은 몫(걸음 단위, 0 이상 1 미만 — 상태 코덱이 밖의 값 · NaN 을 거절한다)
        PROPERTY( RuntimeState, Min = 0, Watch = "StepEncounter.BattleCount", Tooltip = "Battles opened in this match" )
        int32 _battleCount{ 0 };
    };
} // namespace sw
