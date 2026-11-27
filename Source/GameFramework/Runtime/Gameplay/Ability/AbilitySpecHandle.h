/**
 * @file AbilitySpecHandle.h
 * @brief 부여된 어빌리티를 가리키는 발급 핸들입니다(0 은 무효, 한 번 쓴 id 는 다시 쓰지 않는다). 언리얼 `FGameplayAbilitySpecHandle` 자리.
 */
#pragma once
#include "Core/Foundation/Types.h"

namespace sw
{
    /** @brief 부여된 어빌리티 하나를 가리키는 핸들입니다(언리얼의 `FGameplayAbilitySpecHandle` 에 해당). */
    struct AbilitySpecHandle
    {
        uint64 _id{ 0 };

        /** @brief 발급된 핸들이면 true 입니다. */
        constexpr bool isValid() const { return _id != 0; }
        /** @brief 같은 스펙을 가리키는지 비교합니다. */
        constexpr bool operator==( const AbilitySpecHandle& other ) const { return _id == other._id; }
        /** @brief 다른 스펙을 가리키는지 비교합니다. */
        constexpr bool operator!=( const AbilitySpecHandle& other ) const { return _id != other._id; }
    };
} // namespace sw
