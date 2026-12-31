/**
 * @file GroundWalkSettings.h
 * @brief 점 이동 디렉터(JRPG · 몬스터 수집 · 몬스터 사냥)의 플레이어가 땅 위를 걷는 설정입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Game/Framework/Runtime/World/Query/WalkSweep.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct GroundWalkSettings
     * @brief 빠르기 · 몸 반지름 · 걸을 수 있는 네모입니다.
     * @details 설정만 든다. 자리(RuntimeState)와 입력 축(NoSave)은 싣는 역할이 달라 디렉터(`GroundWalkGameModeComponent`)가 쥔다 — 한 구조체에 섞으면 설정이 세이브에 실리거나 자리가 빠진다.
     */
    REFLECT()
    struct SW_KIT_BASE_API GroundWalkSettings
    {
        REFLECT_BODY();

        PROPERTY( DisplayName = "Min", Tooltip = "Lowest ground-plane corner the player can walk to" )
        float2 _min{ 0.0f, 0.0f };
        PROPERTY( DisplayName = "Max", Tooltip = "Highest ground-plane corner the player can walk to" )
        float2 _max{ 0.0f, 0.0f };
        PROPERTY( DisplayName = "Move Speed", Min = 0.0, Units = "m/s" )
        float32 _moveSpeed{ 4.0f };
        PROPERTY( DisplayName = "Body Radius", Tooltip = "Radius of the walking body against the static bodies of the scene", Min = 0.05, Units = m, Meta = "Shape=None" )
        float32 _bodyRadius{ 0.3f };

        /** @brief 땅 위 절대 자리 @p ground 에서 입력 축 @p move 로 @p deltaTime 초 걸어(`WalkSweep::walkWithin`) 닿은 새 자리입니다. */
        float2 walk( const GameObjectManager* pManager, const float2& ground, const float2& move, float32 deltaTime ) const
        {
            return WalkSweep::walkWithin( pManager, ground, move * ( _moveSpeed * deltaTime ), _bodyRadius, _min, _max );
        }
    };
} // namespace sw
