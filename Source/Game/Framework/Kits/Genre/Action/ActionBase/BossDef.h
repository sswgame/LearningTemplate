/**
 * @file BossDef.h
 * @brief 여럿이 둘러싸고 때리는 큰 상대 하나의 공통 데이터입니다 — 체력 · 무력화(`<Health>`), 방향 · 부위 타격(`<Strike>`), 도는 빠르기.
 * @details 수렵의 괴물(`BeastHuntMonsterDef`)과 레이드의 관문(`BossRaidGateDef`)이 상속하고 제 칸(공격 · 기믹 · 갈무리)만 더한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/StrikeState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class XMLNode;

    /** @brief 큰 상대 하나의 바탕 정의입니다. */
    REFLECT()
    struct SW_KIT_BASE_API BossDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Min = 0.0 )
        float32 _turnRate{ 2.0f }; ///< 바라보는 쪽을 대상에 맞추는 빠르기(초당 섞는 몫)

        HealthRules _health{};
        StrikeRules _strike{};

        /** @brief 이 상대의 원소 @p node 에서 `<Health>` · `<Strike>` 를 읽습니다. 둘 다 있어야 하고, 없거나 깨졌으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool readBody( const XMLNode& node, ValidationContext& context );
        /** @brief 바라보는 쪽 @p facing 을 @p wanted 쪽으로 @p deltaTime 초만큼 천천히 돌린 단위 벡터입니다. */
        float2 turnFacing( const float2& facing, const float2& wanted, float32 deltaTime ) const;
    };
} // namespace sw
