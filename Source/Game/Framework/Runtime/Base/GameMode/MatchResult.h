/**
 * @file MatchResult.h
 * @brief 한 판(대전 · 전투 · 원정 · 곡)의 결과입니다. 장르 키트마다 따로 두던 결과 enum 을 이 하나로 씁니다.
 * @details `MatchPhase` 와 같은 장르 공통 어휘라 장르 낱말(Victory · Cleared · PlayerWon)은 두지 않는다. 늘 플레이어 쪽에서 본다(Win 은 플레이어가 이겼다).
 *          잡기(몬스터 수집)처럼 결과에 딸린 사실은 규칙이 따로 들고, 결과는 Win 이다.
 *          감시 값이 이름을 내고 상태(세이브 · 넷 스냅샷)가 번호로 저장하므로 뒤에만 추가한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 판의 결과입니다. 리플렉션 열거(감시 값 · 상태 칸이 싣는다)입니다. */
    ENUM()
    enum class MatchResult : uint8
    {
        Ongoing = 0, ///< 판이 끝나지 않았다
        Win,
        Lose,
        Draw,
        Fled, ///< 플레이어가 도망쳐 끝났다(턴제 전투)
    };

    /** @brief 판이 끝났는데 이기지 못했으면 true 입니다(지기 · 비기기 · 도망). HUD 가 진 글을 보일 조건입니다. */
    constexpr bool isEndedWithoutWin( MatchResult result )
    {
        return result != MatchResult::Ongoing && result != MatchResult::Win;
    }
} // namespace sw
