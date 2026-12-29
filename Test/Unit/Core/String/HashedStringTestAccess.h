/**
 * @file HashedStringTestAccess.h
 * @brief 테스트가 intern 풀의 번호 이름 몫을 직접 읽는 곳입니다. 테스트(`Test/`)만 include 한다.
 * @details 이 수는 풀 예산을 확인하는 테스트만 읽어 공개 API 에 없다(`hashed_string.h`).
 */
#pragma once
#include "Core/String/Name/HashedStringPoolStorage.h"
#include "Core/String/Name/hashed_string.h"

#if defined( SW_SHIPPING )
    #error "HashedStringTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct HashedStringTestAccess @brief intern 풀의 번호 이름 몫을 테스트에 엽니다. */
    struct HashedStringTestAccess
    {
        /** @brief 번호 이름 몫에서 센 수입니다(풀이 서기 전이면 0). */
        static uint32 getNumberedNameCount() noexcept
        {
            const HashedStringPoolStorage* const pStorage = HashedStringPool::_s_pInstance;
            return pStorage != nullptr ? pStorage->_numberedNameCount.load( std::memory_order_relaxed ) : 0u;
        }
    };
} // namespace sw
