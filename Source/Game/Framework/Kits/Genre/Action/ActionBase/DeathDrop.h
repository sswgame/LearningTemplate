/**
 * @file DeathDrop.h
 * @brief 죽은 자리에 떨어뜨린 통화 하나입니다(다크 소울의 혈흔 · 할로우 나이트의 그림자). 되찾기 전에 또 떨어뜨리면 앞의 것은 사라집니다.
 * @details 통화를 어디서 빼고 어디에 더할지(지갑 · 재), 잃었을 때의 알림은 쓰는 쪽이 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 떨어뜨린 통화와 그 자리입니다. */
    REFLECT()
    struct SW_KIT_BASE_API DeathDrop
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _area{}; ///< 방 하나뿐인 판이면 빈 이름
        PROPERTY()
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( Min = 0 )
        int32 _amount{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bActive{ SW_FALSE };

        /** @brief @p area 의 @p position 에 @p amount 를 떨어뜨립니다. 놓여 있던 것은 덮어씁니다. */
        void drop( const hashed_string& area, const float2& position, int32 amount );
        /** @brief 같은 방의 @p radius 안(경계 포함)에 섰으면 떨어뜨린 것을 치우고 그 통화를 돌려줍니다. 아니면 빈 값입니다. */
        [[nodiscard]] optional<int32> tryRecover( const hashed_string& area, const float2& position, float32 radius );
    };
} // namespace sw
