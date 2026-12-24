/**
 * @file SquadBurst.h
 * @brief 수집형 분대 전투 규칙입니다(니케): 버스트 1 → 2 → 3 순서 연계와 전원 강화 시간, 엄폐 ↔ 사격과 엄폐물 체력, 동기화 레벨, 편성 보너스.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Duration;
} // namespace sw

namespace sw
{
    /** @brief 분대원 하나의 엄폐 상태입니다. 손을 떼면(`_bFiring` 꺼짐) 숨고 피해는 엄폐물이 받습니다. */
    REFLECT()
    struct SW_GAME_API SquadCover
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        int32 _coverHP{ 100 };
        PROPERTY( Min = 0 )
        int32 _memberHP{ 100 };
        PROPERTY()
        bool _bFiring{ false }; ///< 상태 칸 NOLINT(sw-bool-flag): 집합체다

        /** @brief 피해를 받습니다. 숨었고 엄폐물이 남았으면 엄폐물이 받고, 넘친 몫은 사라집니다. */
        void takeDamage( int32 damage );
    };
} // namespace sw

namespace sw
{
    /** @brief 버스트 연계 상태입니다. */
    REFLECT()
    class SW_GAME_API SquadBurst
    {
    public:
        REFLECT_BODY();

        static constexpr int32   kStageCount            = 3;
        static constexpr int32   kFormationMinCount     = 3;
        static constexpr float32 kPartialFormationBonus = 1.05f;
        static constexpr float32 kFullFormationBonus    = 1.1f;
        static constexpr float32 kNoFormationBonus      = 1.0f;

        /** @brief 다음 단계(1 → 2 → 3)를 발동합니다. 순서가 아니거나 전원 강화 중이면 false 입니다. 3 단계가 전원 강화를 엽니다. */
        [[nodiscard]] bool tryBurst( int32 stage, Duration fullBurstDuration );
        void               update( GameSeconds frameTime );
        bool               isFullBurst() const { return _fullBurst.isActive(); }
        int32              getStage() const { return _stage; }

        /** @brief 동기화 장치입니다 — 상위 @p topCount 명의 가장 낮은 레벨까지 낮은 캐릭터가 따라갑니다. */
        static int32 computeSyncedLevel( const vector<int32>& listLevel, int32 ownLevel, int32 topCount );
        /** @brief 같은 기업 · 속성이 셋 이상이면 +5%, 모두 같으면 +10% 인 편성 보너스 배율입니다. */
        static float32 computeFormationBonus( const vector<hashed_string>& listTag );

    private:
        PROPERTY( RuntimeState )
        Countdown _fullBurst{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _stage{ 0 };
    };
} // namespace sw
