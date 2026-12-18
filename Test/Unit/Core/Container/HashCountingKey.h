/**
 * @file HashCountingKey.h
 * @brief 해시될 때마다 가리키는 수를 올리는 테스트용 키입니다(Tests 폴더라 배포에 없다).
 * @details `DefaultHash` 가 `computeHash()` 를 부르므로, 한 컨테이너 연산이 키를 몇 번 해시하는지 센다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include <cstddef>

namespace sw::test
{
    struct HashCountingKey
    {
        int32   _value{ 0 };
        uint32* _pHashCount{ nullptr };

        size_t computeHash() const noexcept
        {
            ++*_pHashCount;
            return static_cast<size_t>( _value );
        }
        bool operator==( const HashCountingKey& other ) const noexcept { return _value == other._value; }
    };
} // namespace sw::test
