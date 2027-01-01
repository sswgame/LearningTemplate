/**
 * @file AbilityActions.h
 * @brief 어빌리티 · 체력 동작의 칸입니다 — `ability.applyEffect` · `ability.removeEffect` · `ability.removeStacks` · `ability.grant` · `ability.activate` · `health.kill`.
 * @details 대상은 실행기가 채운 대상 칸(`GameplayAuthorityInfo::setActionTarget`)이고 서버(와 혼자 하는 게임)만 바꾼다(지역 효과는 대상 역할마다, 대화 · 행동 트리도 채우면 같은 이름이 든다). 건 이펙트는 `ActionSourceContextKey` 의
 *          길(`volume:<이름>` · `surface:<종류>`)을 실어 Ability 디버거가 출처를 보이고, `ability.removeEffect` 가 이펙트 이름 없이 불리면 그 길의 것만 지운다.
 *          값(`value=damage`)은 실행기가 그 순간 계산한 수(`ActionValuesContextKey`)를 SetByCaller 로 넣는다 — 저항 · 면역은 이펙트의 실행 · 수정자(대상 쪽)가 깎는다.
 *          언리얼 GAS 의 Apply/Remove GameplayEffect · Give/TryActivate Ability 노드의 자리다(기억).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"

namespace sw
{
    class AbilityCatalog;
    class GameActionCall;

    /**
     * @struct AbilityActions
     * @brief 동작 칸이 가리키는 카탈로그 id 를 읽을 때 봅니다(지역 프로필 로드 — 모르는 이펙트 · 어빌리티면 로드 실패).
     */
    struct SW_GAME_API AbilityActions
    {
        /**
         * @brief 호출 @p call 이 이 파일의 동작이면 카탈로그에 있는 id 인지 봅니다. 다른 동작은 true 입니다. 틀리면 까닭을 오류 로그로 남깁니다.
         * @param pCatalog 게임의 어빌리티 카탈로그. 없으면 이 파일의 동작은 쓸 수 없으므로 false 입니다.
         */
        [[nodiscard]] static bool validateReferences( const GameActionCall& call, const AbilityCatalog* pCatalog, string_view sourceName );
    };
} // namespace sw
