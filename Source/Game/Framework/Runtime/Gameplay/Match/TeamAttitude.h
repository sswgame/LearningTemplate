/**
 * @file TeamAttitude.h
 * @brief 두 팀 사이의 태도(아군, 중립, 적)를 판정합니다. 팀은 판이 매긴 번호(0 부터)이고 `kNoTeam` 은 팀 없음입니다.
 * @details 언리얼의 `ETeamAttitude` 와 `FGenericTeamId` 에 해당한다. 팀 번호는 `MatchState::addTeam` 과 `RTSSimulation::addPlayer` 가 매기는 배열 인덱스이므로
 *          int32 그대로 둔다(언리얼은 uint8 이고 NoTeam 이 255). 판정기 교체(동맹 테이블, 팀킬 허용)는 쓰는 판이 생기면 여기에 추가한다.
 *          장르 키트도 팀을 이 번호로 두고 두 편 판은 `kPlayerTeam` · `kEnemyTeam` 을 그대로 쓴다. 키트마다 팀 enum 이나 같은 수의 상수를 따로 두지 않는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 한 팀이 다른 팀을 보는 태도입니다. */
    ENUM()
    enum class TeamAttitude : uint8
    {
        Friendly = 0, ///< 같은 팀
        Neutral,      ///< 어느 한쪽이 팀 없음
        Hostile,      ///< 다른 팀
    };

    inline constexpr int32 kNoTeam = constant::invalid_index::kInt32; ///< 팀 없음. 누구와도 중립이다
    /** @brief 두 편으로 싸우는 판의 팀 번호입니다(더한 차례 그대로 플레이어 편 0 · 적 편 1). 키트가 같은 수를 제 상수로 다시 적지 않는다. 편이 셋 이상인 판은 `MatchState::addTeam` 이 매긴 번호에 역할 이름을 붙인다. */
    inline constexpr int32 kPlayerTeam = 0;
    inline constexpr int32 kEnemyTeam  = 1;

    /** @brief 팀 번호 둘의 관계를 정합니다(언리얼 `FGenericTeamId::GetAttitude` 자리). 판 규칙(`MatchState`)과 장르 키트가 같은 규칙을 쓴다. */
    struct TeamAttitudeInfo
    {

        /** @brief 서로 적이면 true 입니다. */
        [[nodiscard]] static constexpr bool isHostileTeam( const int32 team, const int32 other )
        {
            return computeAttitude( team, other ) == TeamAttitude::Hostile;
        }

        /** @brief 같은 팀이면 true 입니다. 팀 없음끼리는 같은 팀이 아닙니다. */
        [[nodiscard]] static constexpr bool isFriendlyTeam( const int32 team, const int32 other )
        {
            return computeAttitude( team, other ) == TeamAttitude::Friendly;
        }

    private:
        /** @brief @p team 이 @p other 를 보는 태도입니다. 어느 한쪽이 팀 없음(음수)이면 중립이고, 같으면 아군이고, 다르면 적입니다. */
        [[nodiscard]] static constexpr TeamAttitude computeAttitude( const int32 team, const int32 other )
        {
            if ( team < 0 || other < 0 )
                return TeamAttitude::Neutral;
            return team == other ? TeamAttitude::Friendly : TeamAttitude::Hostile;
        }
    };

} // namespace sw
