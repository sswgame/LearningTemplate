/**
 * @file VisitorPatience.h
 * @brief 줄 · 자리에서 기다리는 손님의 인내입니다. 놀이공원 손님과 식당 손님이 같이 씁니다.
 * @details 시간 단위는 쓰는 쪽의 것입니다(공원은 게임 초, 식당은 게임 분). 참을 수 있는 시간은 설정 · 성향 데이터라 인자로 받고, 저장하는 것은 기다린 시간뿐입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 손님 하나가 이번 차례를 기다린 시간입니다. */
    REFLECT()
    struct SW_GAME_API VisitorPatience
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        float32 _waited{ 0.0f }; ///< 이번 줄 · 자리를 기다린 시간

        /** @brief 새 기다림을 시작합니다. */
        void start() { _waited = 0.0f; }
        /** @brief @p elapsed 만큼 더 기다립니다. @p patience 를 넘겼으면 true 입니다(손님이 포기한다). */
        [[nodiscard]] bool advance( float32 elapsed, float32 patience );
        /** @brief 참을 수 있는 시간 @p patience 에 견준 기다린 비율(0..1)입니다. */
        float32 computeWaitRatio( float32 patience ) const;
    };
} // namespace sw
