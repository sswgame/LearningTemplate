/**
 * @file HashedStringTestAccess.h
 * @brief 테스트가 intern 풀의 칸 수를 직접 읽는 곳입니다. 테스트(`Test/`)만 include 한다.
 * @details 두 수는 풀 예산 · 중복 intern 을 확인하는 테스트만 읽어 공개 API 에 없다(`hashed_string.h`).
 */
#pragma once
#include "Core/String/Name/hashed_string.h"

#if defined( SW_SHIPPING )
    #error "HashedStringTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct HashedStringTestAccess @brief intern 풀의 private 칸 수를 테스트에 엽니다. */
    struct HashedStringTestAccess
    {
        static uint32 getInternedCount() noexcept { return hashed_string::getInternedCount(); }
        static uint32 getNumberedNameCount() noexcept { return HashedStringPool::getNumberedNameCount(); }
    };
} // namespace sw
